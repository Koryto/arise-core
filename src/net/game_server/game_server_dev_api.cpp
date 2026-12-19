// Out-of-line GameServer members split from game_server_dev_api.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows

#if AOC_HAS_DEV_API


/// One placed creature as the dev API answers it.
nlohmann::json GameServer::dev_creature_json(const std::string& id, uint64_t actor) {
    nlohmann::json out{{"id", id}, {"actor", fmt::format("{:#x}", actor)}};
    if (const auto* npc = npc_combat_.find(actor)) {
        out["class"] = npc->archetype;
        out["level"] = npc->level;
        out["rank"] = npc->elite_rank;
        out["hp"] = {npc->health, npc->max_health};
        out["alive"] = npc->alive();
        out["at"] = {std::round(npc->x), std::round(npc->y), std::round(npc->z)};
    }
    return out;
}


/// Takes a placed creature off the board for good, the one way a population actor leaves the world whole
/// (`retire_population_corpse`): closed on every connection, its combat state, AI, zone and NetGUID block let go.
/// It has no point, so nothing waits for it. Its class, or nothing for an id the dev API never placed.
std::optional<std::string> GameServer::remove_dev_creature(const std::string& id, const std::string& by) {
    const auto it = dev_spawns_.find(id);
    if (it == dev_spawns_.end()) return std::nullopt;
    const auto actor = it->second;
    std::string archetype;
    if (const auto entry = population_actors_.find(actor); entry != population_actors_.end())
        archetype = entry->second.placement.archetype;
    retire_placed_creature(actor, "a dev API despawn");
    dev_spawns_.erase(it);
    spdlog::info("[DevApi] creature {} ({}) actor={:#x} despawned by {}", id, archetype, actor, by);
    return archetype;
}


/// creature.spawn: `count` of the class on a ring of `spread_m` round (x, y), each on the floor there
/// (resource_floor_z, the rule a resource node placed at a point stands by), facing `yaw`.
aoc::net::CommandAnswer GameServer::place_dev_creatures(const nlohmann::json& p, const std::string& by) {
    using aoc::net::CommandAnswer;
    if (!population_initialized_ || !config_.native_mode)
        return CommandAnswer::refused("unavailable", "the world population is off on this server (replay or relay "
                                                     "mode, or no monster population)");
    std::string refusal;
    const auto definition = find_mob_class(p.at("template").get<std::string>(), refusal);
    if (!definition) return CommandAnswer::refused("not_found", refusal);
    const auto count = p.value("count", int64_t{1});
    const auto level = p.value("level", int64_t{1});
    if (count < 1 || count > kGmSpawnLimit)
        return CommandAnswer::refused("bad_params", fmt::format("count is 1-{}", kGmSpawnLimit));
    if (level < 1 || level > static_cast<int64_t>(kGmSpawnLevelMax))
        return CommandAnswer::refused("bad_params", fmt::format("level is 1-{}", kGmSpawnLevelMax));
    // Checked as given, before it is narrowed: 4294967298 would otherwise pass as rank 2.
    const int64_t asked_rank = p.contains("rank") ? p.at("rank").get<int64_t>()
                                                  : definition->elite_rank_at(static_cast<int>(level));
    if (asked_rank < 0 || asked_rank > static_cast<int64_t>(kGmSpawnRankMax))
        return CommandAnswer::refused("bad_params", fmt::format("rank is 0-{}", kGmSpawnRankMax));
    const int rank = static_cast<int>(asked_rank);
    auto behaviour = aoc::world::MobBehaviour::Data;
    if (p.contains("behaviour")) {
        const auto named = aoc::world::behaviour_from_word(p.at("behaviour").get<std::string>());
        if (!named) return CommandAnswer::refused("bad_params", "behaviour is data, hostile, defensive, passive or stationary");
        behaviour = *named;
    }
    const double spread_cm = p.value("spread_m", 2.0) * 100.0;
    if (!(spread_cm >= 0) || spread_cm > 5000)
        return CommandAnswer::refused("bad_params", "spread_m is 0-50");
    const double x = p.at("x").get<double>(), y = p.at("y").get<double>();
    const auto near_z = p.contains("z") ? std::optional<double>(p.at("z").get<double>()) : std::nullopt;
    // The typed map adapter rechecks this proof immediately before this call. Its one exact native floor
    // must not be replaced by the terrain height above a cave or beneath a bridge.
    const bool reviewed_floor = p.contains("navmesh_proof");
    if (reviewed_floor && (count != 1 || !near_z))
        return CommandAnswer::refused("bad_params", "A reviewed map point places one creature at its exact floor");
    const double yaw = p.value("yaw", 180.0);
    ensure_stat_design();
    if (!stat_design_) return CommandAnswer::refused("unavailable", "stat design data is missing");
    // Every point checked before any creature stands, so a batch is all there or not at all.
    std::vector<std::array<double, 3>> points;
    for (int64_t i = 0; i < count; ++i) {
        const double angle = count == 1 ? 0.0 : 2.0 * 3.14159265358979323846 * static_cast<double>(i) / count;
        const double px = x + (count == 1 ? 0.0 : spread_cm * std::cos(angle));
        const double py = y + (count == 1 ? 0.0 : spread_cm * std::sin(angle));
        const auto floor = reviewed_floor ? near_z : resource_floor_z(px, py, near_z);
        if (!floor)
            return CommandAnswer::refused("bad_params", fmt::format("no floor known at ({:.0f}, {:.0f}): give z", px, py));
        const std::array<double, 3> point{px, py, *floor + aoc::world::standing_height_of(definition)};
        if (!aoc::net::valid_character_position(point))
            return CommandAnswer::refused("bad_params", fmt::format("outside the world: ({:.0f}, {:.0f}, {:.0f})",
                                                                    point[0], point[1], point[2]));
        points.push_back(point);
    }
    aoc::net::CommandAnswer out;
    auto spawned = nlohmann::json::array();
    for (const auto& point : points) {
        aoc::world::NpcPlacement placement;
        placement.id = "dev-" + std::to_string(++dev_spawn_counter_);
        placement.archetype = definition->archetype;
        placement.monster_definition = definition;
        placement.body_radius_cm = definition->body_radius_cm;
        placement.role = aoc::world::NpcRole::Ambient;
        placement.level = static_cast<int>(level);
        placement.elite_rank = rank;
        placement.respawn_seconds = placement.respawn_seconds_min = placement.respawn_seconds_max = 0;
        placement.x_cm = point[0];
        placement.y_cm = point[1];
        placement.z_cm = point[2];
        placement.yaw_deg = yaw;
        placement.behaviour = behaviour;
        const auto& entry = stand_placed_creature(std::move(placement));
        const auto actor = entry.guids.actor.ObjectId;
        dev_spawns_[entry.placement.id] = actor;
        spdlog::info("[DevApi] creature {} actor={:#x} class={} level={} rank={} HP={} at ({:.0f}, {:.0f}, {:.0f}) "
                     "{} by {}",
                     entry.placement.id, actor, entry.placement.archetype, entry.placement.level, rank,
                     entry.placement.health, point[0], point[1], point[2], aoc::world::behaviour_name(behaviour), by);
        spawned.push_back(dev_creature_json(entry.placement.id, actor));
    }
    std::string ids;
    for (const auto& one : spawned) ids += (ids.empty() ? "" : ", ") + one.at("id").get<std::string>();
    out.say(fmt::format("Placed {} x {} level {} rank {} {} at ({:.0f}, {:.0f}): {}", count, definition->archetype,
                        level, rank, aoc::world::behaviour_name(behaviour), x, y, ids));
    out.data = {{"spawned", std::move(spawned)}, {"class", definition->archetype},
                {"display_name", definition->display_name}};
    return out;
}


/// The connection an op's `target` names (DevTools::player), or the refusal to answer with.
std::optional<std::string> GameServer::dev_api_player_key(const nlohmann::json& p, aoc::net::CommandAnswer& refusal) {
    std::string code, why;
    const auto found = dev_->player(p.at("target").get<std::string>(), code, why);
    if (!found) {
        refusal = aoc::net::CommandAnswer::refused(code, why);
        return std::nullopt;
    }
    return found->client_key;
}
#endif
