// Out-of-line GameServer members split from creature_adds.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows


/// Start-up (after the monster population): the catalog, read in native mode only. A missing or malformed file leaves the
/// effects standing no creature, said once.
void GameServer::creature_adds_start() {
    if (!config_.native_mode || is_relay_mode()) return;
    try {
        creature_adds_catalog_.emplace(
            aoc::creature_adds::SpawnNpcCatalog::load(config_.design_directory / aoc::creature_adds::SpawnNpcCatalog::kFile));
    } catch (const std::exception& error) {
        spdlog::warn("[CreatureAdds] no effect stands a creature: {}", error.what());
        return;
    }
    aoc::creature_adds::CreatureAdds::Limits limits;
    limits.max_per_chain = static_cast<size_t>(creature_ai().adds.max_per_chain);
    creature_adds_.emplace(*creature_adds_catalog_, creature_adds_relay_, [this] {
        return std::uniform_real_distribution<double>(0.0, 1.0)(creature_adds_random_);
    }, limits);
    spdlog::info("[CreatureAdds] {} records of {} effects", creature_adds_catalog_->spawns(), creature_adds_catalog_->effects());
}


/// The effect engine's `effect_landed`: the owner's key, the actor it landed on and its record's id.
void GameServer::creature_adds_landed(const std::string& owner_key, uint64_t actor, uint64_t effect_id) {
    if (creature_adds_) creature_adds_->landed(owner_key, actor, effect_id);
}


/// Every combat pass, next to `tick_dynamic_events`: what landed stands, the adds whose reason has come go, the dead ones'
/// corpses are swept.
void GameServer::tick_creature_adds() {
    if (!creature_adds_) return;
    creature_adds_->tick(std::chrono::steady_clock::now());
    sweep_creature_add_corpses();
}


// ---- the sink -----------------------------------------------------------------------------------------------------------

/// A creature as the tracker asks of it; a character (the target of an effect) answers with its place alone.
std::optional<aoc::creature_adds::CreatureView> GameServer::creature_add_view(uint64_t actor) {
    aoc::creature_adds::CreatureView view;
    if (const auto* npc = npc_combat_.find(actor)) {
        view.at = {npc->x, npc->y, npc->z};
        view.yaw_deg = npc_facing(*npc);
        view.level = npc->level;
        view.alive = npc->alive();
        const auto* fight = npc_aggro_.find(actor);
        view.fighting = fight && !fight->hate.empty();
        // A world boss's chain is not capped (config/creature-ai.json `adds`): a world-boss placement, or a creature of
        // the elite rank the settings name -- 5, the world bosses' own EliteLevelRanks, which carries an event's boss too.
        const double uncapped_rank = creature_ai().adds.uncapped_elite_rank;
        const auto* placement = npc_population_placement(actor);
        view.uncapped = (placement && placement->world_boss) || (uncapped_rank > 0 && npc->elite_rank >= uncapped_rank);
        return view;
    }
    if (const auto body = combat_sight_body(actor)) {
        view.at = {body->centre[0], body->centre[1], body->centre[2]};
        view.alive = true;
        return view;
    }
    return std::nullopt;
}


/// One add stands at `at`: its class's Blueprint, the level the tracker worked out, respawn 0. 0 when it cannot.
uint64_t GameServer::creature_add_stand(const aoc::creature_adds::SpawnRecord& record, aoc::creature_adds::Vec3 at, double yaw_deg, int level,
                            uint64_t instigator) {
    if (!config_.native_mode || is_relay_mode() || !population_initialized_) return 0;
    try {
        ensure_stat_design();
        if (!stat_design_) throw std::runtime_error("stat design data is missing");
        const auto definition = monster_spawns_.catalog(config_.monster_blueprints).find(record.actor);
        if (!definition || definition->class_path != record.actor)
            throw std::runtime_error("unsupported exact class_path: " + record.actor);
        aoc::world::NpcPlacement placement;
        placement.id = "creature-add-" + std::to_string(++creature_add_counter_);
        placement.archetype = definition->archetype;
        placement.monster_definition = definition;
        placement.body_radius_cm = definition->body_radius_cm;
        placement.role = aoc::world::NpcRole::Ambient;
        placement.region = "CREATUREADD";
        placement.level = level;
        placement.elite_rank = definition->elite_rank_at(level);
        placement.respawn_seconds = placement.respawn_seconds_min = placement.respawn_seconds_max = 0;
        // An add stands on the floor its summoner stands on: the navmesh's floor within 4 m of the point's height, which the
        // instigator's own height gives (GetLocation, or an offset from it). gm_authored_spot looks for the world's ground,
        // and in a cave whose interior this server has no collision for it found the landscape over it: the Ursine Caves'
        // frost spiderlings stood 47.6 m over their spider, found no way to its target and leashed home 5 s later (live
        // 2026-11-14 22:24 UTC). Off the navmesh, gm_authored_spot's answer is kept only within 3 m of that height.
        const double standing = aoc::world::standing_height_of(definition);
        std::array<double, 3> spot{at.x, at.y, at.z};
        if (const auto floor = nav_floor_under(at.x, at.y, at.z, standing)) {
            spot[2] = *floor + standing;
        } else {
            const auto ground = gm_authored_spot(definition, at.x, at.y, at.z, /*own_body=*/true);
            if (std::abs(ground[2] - at.z) <= 300.0) spot = ground;
        }
        placement.x_cm = spot[0];
        placement.y_cm = spot[1];
        placement.z_cm = spot[2];
        placement.yaw_deg = yaw_deg;
        placement.behaviour = aoc::world::MobBehaviour::Data;
        // A world boss's add is the boss's: its health and damage take world_boss_health and world_boss_damage too.
        if (const auto* summoner = npc_combat_.find(instigator)) placement.world_boss_tuned = summoner->world_boss_tuned;
        const auto& entry = stand_placed_creature(std::move(placement));
        const auto actor = entry.guids.actor.ObjectId;
        npc_scan_grid_.built = false;  // gathered again at the next ask, as a GM spawn is
        creature_add_actors_.insert(actor);
        if (definition->class_path == aoc::world_bosses::kTumokMushroomClass ||
            definition->archetype == "CyclopsShaman_TotemTreeMushroom") {
            // Apply retail 20 s growth visual (`CyclopsShamanMushroom_Grow_Buff`, 0x5429e3d79f9d0003:
            // NS_MushroomGrow + ScaleAmount 0.5 / ScaleTime 10.0) and register maturity timer with Tumok.
            hold_npc_self_effect(
                actor, {0x5429e3d79f9d0003ULL, "CyclopsShamanMushroom_Grow_Buff", 1, false}, "mushroom spawn");
            const uint64_t owner = attached_characters_.owner_of_attached(instigator).value_or(instigator);
            tumok_mushrooms().on_mushroom_spawned(owner, actor, std::chrono::steady_clock::now());
        }
        return actor;
    } catch (const std::exception& error) {
        spdlog::warn("[CreatureAdds] {:#x}: {} ({}) cannot be stood: {}", instigator, record.actor, record.name, error.what());
        return 0;
    }
}


/// A living add goes at once. A dead one is never handed here: its corpse is the sweep's.
void GameServer::creature_add_retire(uint64_t actor, const std::string& why) {
    creature_add_actors_.erase(actor);
    if (tumok_mushrooms_) tumok_mushrooms_->on_mushroom_gone(actor);
    if (!population_actors_.count(actor)) return;
    retire_placed_creature(actor, "its creature add was retired");
    spdlog::debug("[CreatureAdds] {:#x} retired: {}", actor, why);
}


/// `from`'s hate map on `to`: every key, with `from`'s own damage and threat when `values`, else threat 1 and damage 0, as a link
/// from a friend (no spread to the add's own friends).
void GameServer::creature_add_copy_threat(uint64_t from, uint64_t to, bool values) {
    const auto* fight = npc_aggro_.find(from);
    if (!fight) return;
    const auto now = std::chrono::steady_clock::now();
    const auto hate = fight->hate;  // `add_hate` may touch the map this points into
    for (const auto& [key, entry] : hate)
        npc_aggro_.add_hate(to, key, values ? entry.damage : 0.0f, values ? entry.threat : 1.0f, now, /*link=*/true);
}


// ---- deaths and corpses -------------------------------------------------------------------------------------------------

/// Every death of the pass (`tick_population_slots`, beside `note_dynamic_event_deaths`): an add never stands up again, and its
/// corpse is on the corpse clock whatever killed it.
void GameServer::note_creature_add_deaths(const std::vector<uint64_t>& deaths) {
    if (creature_add_actors_.empty()) return;
    for (const auto actor : deaths) {
        if (!creature_add_actors_.count(actor)) continue;
        npc_combat_.never_respawn(actor);
        if (const auto* npc = npc_combat_.find(actor); npc && npc->died_at.time_since_epoch().count() != 0)
            ensure_population_corpse(actor, npc->died_at);
        creature_add_corpses_.insert(actor);
    }
}


/// The adds that died and whose corpse has gone: off the board.
void GameServer::sweep_creature_add_corpses() {
    for (auto it = creature_add_corpses_.begin(); it != creature_add_corpses_.end();) {
        const auto actor = *it;
        if (population_actors_.count(actor) && mob_corpses_.count(actor)) {
            ++it;
            continue;
        }
        if (population_actors_.count(actor)) retire_placed_creature(actor, "its creature add's corpse is gone");
        creature_add_actors_.erase(actor);
        it = creature_add_corpses_.erase(it);
    }
}
