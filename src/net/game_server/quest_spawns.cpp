// Out-of-line GameServer members split from quest_spawns.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows


/// One ActivateSpawns or DeactivateSpawns of a story quest, run: the text for the log. A restore's activation passes
/// `creatures` false for a set whose creatures no running objective counts (world/quest_spawns.h "Restore").
std::string GameServer::quest_spawn_run(const aoc::world::StorySpawnRequest& request, bool creatures) {
    if (!quest_spawns_)
        return fmt::format("{} {:#x}: this server places no quest spawns (native mode with quest objects only)",
                           request.activate ? "ActivateSpawns" : "DeactivateSpawns", request.set);
    return request.activate ? quest_spawns_->activate(request.set, creatures, request.owner())
                            : quest_spawns_->deactivate(request.set, request.owner());
}


/// A character's story book was read from the store: the sets its running quests have turned on are turned on again
/// (world/quest_spawns.h "Restore"), their creatures where a running objective counts them. Nothing is turned off. The
/// sets of an instanced objective come back as `character`'s own.
void GameServer::quest_spawns_restore(const std::string& who, const std::string& character, const aoc::world::StoryQuestBook& book) {
    for (const auto& spawn : aoc::world::story_spawns_restored(book, story_catalog(), quest_objects_, character))
        spdlog::info("[Quest] {} ({}): {}", who, spawn.request.why, quest_spawn_run(spawn.request, spawn.creatures));
}


/// The object stands (`stands`) or is gone, for `owner` (a character id; empty: the shared set). Whether it is there is the
/// component's answer for each viewer (`quest_object_absent`), which the world tick turns into an open or a close; a character's own
/// set also gives and takes the character's record of use at the site (`QuestObjectSite::own`), so a horn that character used
/// is used for them alone, and a stand that comes again keeps the record it has.
void GameServer::quest_spawn_object(const aoc::world::QuestObjectPlacement& object, bool stands, const std::string& owner) {
    for (auto& site : quest_object_sites_) {
        if (site.object != object.index) continue;
        const bool changed = owner.empty() ? true : stands ? site.own.try_emplace(owner).second : site.own.erase(owner) > 0;
        if (changed)
            spdlog::info("[QuestSpawn] {} {}{}", quest_object_words(site), stands ? "stands" : "is gone",
                         owner.empty() ? std::string() : " for " + owner);
        return;
    }
    spdlog::info("[QuestSpawn] {} ({:#x}) has no site on this server", object.record, object.spawn);
}


/// The creature stands as a population actor at the generator's point, unless one of its spawn lives for `owner`: one actor
/// for each (owner, spawn, entry), a stand of its own each (`++quest_spawn_serial_` is in the placement id its NetGUID block is
/// minted from), so the actor one character's set stood is never the actor another's is handed.
void GameServer::quest_spawn_stand(const aoc::world::QuestSpawnedCreature& creature, const std::string& owner) {
    if (!population_initialized_ || !config_.native_mode) {
        spdlog::info("[QuestSpawn] {} is not stood: the world population is off on this server", creature.record);
        return;
    }
    if (const auto known = quest_spawn_actors_.find(owner, creature.spawn, creature.index)) {
        const auto* npc = npc_combat_.find(*known);
        if (population_actors_.count(*known) && npc && npc->alive()) {
            spdlog::info("[QuestSpawn] {} stands already (actor={:#x})", creature.record, *known);
            return;
        }
        quest_spawn_actors_.unbind(owner, creature.spawn, creature.index);   // killed, or gone: a new one stands
    }
    try {
        ensure_stat_design();
        if (!stat_design_) throw std::runtime_error("stat design data is missing");
        const auto definition = monster_spawns_.catalog(config_.monster_blueprints).find(creature.class_path);
        if (!definition || definition->class_path != creature.class_path)
            throw std::runtime_error("unsupported exact class_path: " + creature.class_path);
        aoc::world::NpcPlacement placement;
        placement.id = fmt::format("questspawn:{:x}:{}", creature.spawn, ++quest_spawn_serial_);
        placement.archetype = definition->archetype;
        placement.monster_definition = definition;
        placement.body_radius_cm = definition->body_radius_cm;
        placement.role = aoc::world::NpcRole::Ambient;
        placement.region = "QUESTSPAWN";
        placement.level = creature.level;
        placement.elite_rank = definition->elite_rank_at(creature.level);
        placement.definition_guid = creature.asset;
        placement.spawn_record = creature.spawn;   // the t230 instance a Kill objective's kill.spawns names
        // A quest's creature does not respawn: the Helot's data says NoRespawn, the spirits' Refill 1 s is not carried (our
        // rule, uncited: docs/starter-quests.md, the Respawn paragraph); a SHARED set activated again stands it anew, a character's own
        // set does not (QuestSpawns keeps what it stood, so the killed one is not asked for again).
        placement.respawn_seconds = placement.respawn_seconds_min = placement.respawn_seconds_max = 0;
        placement.x_cm = creature.x_cm;
        placement.y_cm = creature.y_cm;
        placement.z_cm = creature.z_cm;
        placement.yaw_deg = creature.yaw_deg;
        placement.behaviour = aoc::world::MobBehaviour::Data;
        const auto& entry = stand_placed_creature(std::move(placement));
        const auto actor = entry.guids.actor.ObjectId;
        quest_spawn_actors_.bind(owner, creature.spawn, creature.index, actor);
        spdlog::info("[QuestSpawn] {} entry {} ({}) stands{}: actor={:#x} level={} HP={} at ({:.0f}, {:.0f}, {:.0f}) facing {:.1f}",
                     creature.record, creature.index, entry.placement.archetype,
                     owner.empty() ? std::string() : " for " + owner, actor, entry.placement.level, entry.placement.health,
                     creature.x_cm, creature.y_cm, creature.z_cm, creature.yaw_deg);
    } catch (const std::exception& ex) {
        spdlog::warn("[QuestSpawn] {} cannot be stood: {}", creature.record, ex.what());
    }
}


/// The creature goes off the board, alive or a corpse (`retire_placed_creature`, as a dev API despawn does): `owner`'s own
/// and nobody else's.
void GameServer::quest_spawn_remove(const aoc::world::QuestSpawnedCreature& creature, const std::string& owner) {
    const auto known = quest_spawn_actors_.unbind(owner, creature.spawn, creature.index);
    if (!known) {
        spdlog::info("[QuestSpawn] {} is not standing", creature.record);
        return;
    }
    const auto actor = *known;
    retire_placed_creature(actor, "a quest spawn set deactivated");
    spdlog::info("[QuestSpawn] {} (actor={:#x}) is gone", creature.record, actor);
}


/// A character left the world (`forget_connection_locked`, every departure): its own sets are taken away, with the used state
/// of their objects and their creatures, through the same calls a DeactivateSpawns makes. The shared sets stay. Its next login
/// gives them back (`quest_spawns_restore`). Our rule, uncited (docs/starter-quests.md 9.4).
void GameServer::quest_spawns_forget_character(const std::string& character) {
    if (!quest_spawns_ || character.empty()) return;
    const auto said = quest_spawns_->drop_owner(character);
    if (!said.empty()) spdlog::info("[QuestSpawn] {} left the world: {}", character, said);
}


/// The creatures near (x, y) that are `character`'s to meet (`NpcCombatWorld::nearby` beside it): the creatures of another
/// character's quest are left out (world/quest_spawn_actors.h). Every place a player's area, projectile or pet gathers
/// creatures to hit asks this instead, so one character's cast never reaches another's quest creature.
std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant&>> GameServer::creatures_near_for(const std::string& character, double x, double y,
                                                                                      double reach_cm, double body_scale) {
    auto found = npc_combat_.nearby(x, y, reach_cm, body_scale);
    if (!quest_spawn_actors_.any_owned()) return found;
    std::vector<std::pair<uint64_t, const aoc::world::NpcCombatant&>> out;
    out.reserve(found.size());
    for (const auto& one : found)
        if (quest_spawn_actors_.visible_to(character, one.first)) out.emplace_back(one.first, one.second);
    return out;
}


/// Whom the creature `actor` may notice and hate: `everyone`, or -- a creature a character's quest stood -- that character
/// and its pet alone, put in `narrowed`. The contenders are keyed by connection (a pet's by its owner's, `hate_connection`).
const std::vector<aoc::world::Contender>& GameServer::quest_spawn_contenders(uint64_t actor, const std::vector<aoc::world::Contender>& everyone,
                                                                 std::vector<aoc::world::Contender>& narrowed) {
    if (!quest_spawn_actors_.any_owned()) return everyone;
    const auto* owner = quest_spawn_actors_.owner_of(actor);
    if (!owner) return everyone;
    for (const auto& one : everyone) {
        const auto* client = clients_.find(aoc::world::hate_connection(one.key));
        if (client && client->char_id == *owner) narrowed.push_back(one);
    }
    return narrowed;
}
