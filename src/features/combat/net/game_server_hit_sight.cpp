#include "net/game_server/game_server.h"  // first: winsock order on Windows
#include "features/combat/data/item_hit_tags.h"
#include "features/combat/data/tank_wall_interception.h"

#include <fstream>
#include <map>

namespace {
// Read only known actual collision metadata. Unknown records keep their route.
std::optional<double> wall_projectile_radius(const std::filesystem::path& directory, uint64_t record) {
    static thread_local std::map<std::filesystem::path, std::map<uint64_t,double>> caches;
    auto [cache, first] = caches.try_emplace(directory);
    if (first) {
        try {
            std::ifstream input(directory / "projectile-records.json");
            nlohmann::json data;
            if (input) input >> data;
            for (const auto& row : data.value("records", nlohmann::json::array())) {
                if (!row.contains("hits_non_targets") || !row["hits_non_targets"].is_boolean()
                    || !row.contains("collision_radius") || !row["collision_radius"].is_number()) continue;
                if (!aoc::combat::wall_projectile_contact_enabled(row.value("type", std::string{}),
                        row["hits_non_targets"].get<bool>())) continue;
                const auto radius = row["collision_radius"].get<double>();
                const auto id = row.value("projectile_id", std::string{});
                if (!id.empty() && std::isfinite(radius) && radius >= 0)
                    cache->second.emplace(std::stoull(id,nullptr,0),radius);
            }
        } catch (const std::exception&) { cache->second.clear(); }
    }
    const auto found = cache->second.find(record);
    return found == cache->second.end() ? std::nullopt : std::optional(found->second);
}
} // namespace

std::optional<std::array<double, 3>> GameServer::EffectRelay::position_of(uint64_t actor) {
    const auto body = server.combat_sight_body(actor);
    return body ? std::optional(body->centre) : std::nullopt;
}

// Shared body, eye/capsule and cache policy follows the authored sight flags.
bool GameServer::ability_use_in_sight(const ClientState& cs, const std::string& key,
    const aoc::abilities::AbilityDefinition& definition, uint64_t recipient) {
    (void)cs;
    if (targeting_catalog().aim_mode(definition.id) != "unit"
        || !recipient || recipient == character_actor(key)) return true;
    npc_sight();
    if (!targeting_catalog().los().at_use(definition.id)) return true;
    const auto caster = combat_sight_body(character_actor(key));
    const auto target = combat_sight_body(recipient);
    if (!caster || !target) return false;
    const auto query = aoc::combat::hit_sight_check(aoc::combat::SightPhase::Use, true, *caster, target);
    return !query || sight_answer(query->observer.cache_id, query->observer.centre.data(), query->other.cache_id,
        query->other.centre.data(), query->other.half_height_cm, false, query->cached, aoc::world::EffectClock::now());
}

// `fresh` skips the creature-notice cache (2 s, keyed without positions) for a decision taken once at the press.
bool GameServer::targeting_hit_in_sight(const ClientState& cs, const std::string& key,
    const std::string& targeting, uint64_t recipient, bool fresh) {
    (void)cs;
    const auto* record = targeting_catalog().record_named(targeting);
    if (!record || !record->asks_sight_on_hit() || recipient == character_actor(key)) return true;
    const auto caster = combat_sight_body(character_actor(key));
    const auto target = combat_sight_body(recipient);
    if (!caster || !target) return false;
    const auto query = aoc::combat::hit_sight_check(aoc::combat::SightPhase::Hit, true, *caster, target);
    return !query || sight_answer(query->observer.cache_id, query->observer.centre.data(), query->other.cache_id,
        query->other.centre.data(), query->other.half_height_cm, false, query->cached && !fresh,
        aoc::world::EffectClock::now());
}

bool GameServer::direct_hit_in_sight(const ClientState& cs, const std::string& key,
    const ClientState::PendingHit& hit, uint64_t recipient) {
    const auto* definition = ability_catalog().find(hit.ability_id);
    if (hit.projectile && !hit.depth && !hit.source_projectile) {
        // Approximate a physical flight at landing using CURRENT body centres.
        // Do not reinterpret recursive scalar hits or field-producing impacts.
        const auto* keys = ability_hits().find(hit.ability_id);
        const auto projectile = keys ? keys->projectiles.find(hit.projectile) : std::map<int,uint64_t>::const_iterator{};
        if (definition && keys && projectile != keys->projectiles.end()
            && lingering_catalog().left_by(definition->name).empty()) {
            const auto* actual_hit = effect_records().hit_by_id(hit_record_of(hit));
            if (actual_hit && lingering_catalog().spawned_by(actual_hit->name).empty()) {
                const auto radius = wall_projectile_radius(config_.design_directory, projectile->second);
                const auto from = combat_sight_body(hit.source_actor ? hit.source_actor : character_actor(key));
                const auto to = combat_sight_body(recipient);
                if (radius && from && to) {
                    const auto now = aoc::world::EffectClock::now();
                    for (const auto& wall : lingering_zones_.all())
                        if (aoc::combat::tank_wall_intercepts(wall, from->centre, to->centre, *radius, now)) {
                            spdlog::info("[Combat] Tank Wall {} intercepts projectile {:#x}", wall.instance(), projectile->second);
                            return false;
                        }
                }
            }
        }
        return true;
    }
    if (!definition || hit.projectile || hit.depth > 0) return true;
    const auto* timing = timing_catalog().find(definition->name);
    auto targeting_key = timing ? aoc::combat::notify_targeting_key(*timing, hit.animation,
        hit.hit_key, hit.montage, hit.projectile) : std::nullopt;
    if (!targeting_key
        && catalogs_.montage_choices(config_.design_directory).has_instant(definition->name, definition->id)) {
        // A montage-less choice has no animation notify to supply its
        // TargetingKey; an ability with one targeting entry uses that one.
        const auto* keys = ability_hits().find(hit.ability_id);
        if (keys && keys->targeting.size() == 1) targeting_key = keys->targeting.begin()->first;
    }
    // Always evaluate fresh LOS for direct & recursive combat hits so a stale 2-second
    // position-less npc_sight_cache_ entry never silently drops Charge/AoE hits (#1958).
    return !targeting_key || targeting_hit_in_sight(cs, key,
        ability_hits().targeting_of(hit.ability_id, *targeting_key), recipient, /*fresh=*/true);
}

bool GameServer::recursive_hit_in_sight(const ClientState& cs, const std::string& key,
    uint64_t ability, const std::string& targeting, uint64_t recipient) {
    const auto* definition = ability_catalog().find(ability);
    return !definition || targeting_hit_in_sight(cs, key, targeting, recipient, /*fresh=*/true);
}
