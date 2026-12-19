// A GM's creature-class spawn stands in the world for everyone (user, 2026-10-31: "doesnt spawn for everyone in server"). A
// `!mob CyclopsShaman ... at ...` was opened on its spawner's connection alone, through the GM spawn queue and the spawner's own
// NpcSpawnService, so nobody else saw it. Now `spawn_for_gm` stands such a spawn as a world creature (`stand_placed_creature`,
// as the dev API's creature.spawn does), and every gate that limits a GM spawn to its spawner is written
// `!population_actors_.count(actor) && gm_spawn(npc)`, so the population tick opens it on every connection in range and its
// health, death, corpse and kill are everyone's. GameServer needs a live database, so these checks pin it at the call sites;
// the book's own part (`stand`, `owned_by`) is driven in test_gm_spawn_book. A `!spawn` captured template and a training dummy
// stand there too, through their archetype's class, passive (review of the MR: `!spawn`, `!spawn 3` and `!spawn dummy` were
// still the spawner's alone). A bot's body still goes through the queue, and so does everything on a server with no world
// population.
#include "source_pins.h"

namespace {

using namespace source_pins;

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto population = without_comments(read_source(root / "src/net/game_server/monster_population.cpp"));
    const auto movement = without_comments(read_source(root / "src/net/game_server/npc_movement.cpp"));
    const auto attacks = without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp"));
    const auto commands = without_comments(read_source(root / "src/net/game_server/monster_commands.inl"));
    const auto console = without_comments(read_source(root / "src/net/game_server/game_server_console.cpp"));
    const auto cmake = read_source(root / "CMakeLists.txt");
    constexpr auto npos = std::string_view::npos;

    // ---- The spawn: a creature class's and a `!spawn` template's stand in the world, a bot's body is queued -----------
    const auto spawn = between(server, "std::string GameServer::spawn_for_gm(", "void GameServer::drain_gm_spawns()",
                               "spawn_for_gm");
    const auto from_template = spawn.find("const bool from_template = mode == aoc::net::NpcSpawnMode::CapturedTemplate && "
                                          "style.template_in_world &&");
    const auto shared = spawn.find("const bool shared = (mode == aoc::net::NpcSpawnMode::GeneratedBlueprint || "
                                   "from_template) && !player_look &&");
    pin(from_template != npos && shared != npos && from_template < shared,
        "a creature class's spawn and a `!spawn` template's (a dummy's too) stand in the world, not a bot's body",
        "const bool shared = (mode == GeneratedBlueprint || from_template) && !player_look");
    const auto dressed = spawn.find("placement.monster_definition = height_definition;");
    pin(dressed != npos && shared < dressed && has(spawn, "placement.behaviour = aoc::world::MobBehaviour::Passive;"),
        "a template stands as its archetype's class, passive as a captured template always was",
        "placement.monster_definition = height_definition");
    const auto mint = between(population, "PopulationActor GameServer::mint_population_actor(aoc::world::NpcPlacement placement) {",
                              "\n}\n", "mint_population_actor");
    pin(has(mint, "if (placement.dummy) placement.health = aoc::world::kTrainingDummyHealth;") &&
            mint.find("placement.health = aoc::world::kTrainingDummyHealth;") <
                mint.find("if (placement.health <= 0)"),
        "a dummy stood in the world keeps its own health", "kTrainingDummyHealth");
    const auto spawn_command = between(console, "table.add({\"!spawn\",", "kTeleportBesideOffsetCm", "!spawn");
    pin(has(spawn_command, "style.template_in_world = true;"), "`!spawn` asks for its template in the world",
        "style.template_in_world = true");
    const auto bots = between(server, "std::optional<std::string> GameServer::TestBotRelay::",
                              "bool GameServer::TestBotRelay::move_body(", "TestBotRelay's body");
    pin(!has(bots, "template_in_world"), "a bot's body stays on the queue: its relay moves it on its owner's connection",
        "template_in_world");
    pin(has(spawn, "population_initialized_ && config_.native_mode && !is_relay_mode();"),
        "a server with no world population (replay or relay mode) keeps the queue, as the dev API refuses there",
        "population_initialized_ && config_.native_mode && !is_relay_mode()");
    const auto look = spawn.find("if (style.look && definition) {");
    const auto stood = spawn.find("stand_placed_creature(placement)");
    const auto booked = spawn.find("gm_spawn_book_.stand(cs.char_id.empty() ? client_key : cs.char_id, entry.placement);");
    const auto otherwise = booked == npos ? npos : spawn.find("} else {", booked);
    const auto queued = spawn.find("gm_spawn_book_.queue(client_key, cs.addr, placement, mode);");
    pin(look != npos && shared != npos && stood != npos && booked != npos && otherwise != npos && queued != npos,
        "spawn_for_gm stands a class's spawn in the world and books it by character, else queues it",
        "stand_placed_creature / gm_spawn_book_.stand / gm_spawn_book_.queue");
    pin(look < shared && shared < stood && stood < booked && booked < otherwise && otherwise < queued,
        "the seeded look dresses the placement before it stands, and the queue is the other branch", "order");
    pin(has(spawn, "placement.respawn_seconds = placement.respawn_seconds_min = placement.respawn_seconds_max = 0;"),
        "a GM's world creature never stands up again", "respawn_seconds = 0");
    pin(has(spawn, "if (record) placement.boss = record->boss;"), "a boss's record keeps its corpse a boss's", "placement.boss");
    pin(has(spawn, "npc_scan_grid_.built = false;"), "the notice scan gathers its fighters again", "npc_scan_grid_.built");
    pin(spawn.find("cs.gm_spawned.insert(placement.id);") > queued,
        "both kinds are listed as spawned from this connection, for !despawn all, !walk and !nudge", "cs.gm_spawned.insert");

    // ---- The gates: a world creature is everyone's -----------------------------------------------------------------
    const auto watching = between(attacks, "uint32_t GameServer::watching(const ClientState& cs, const aoc::world::NpcCombatant& npc) {",
                                  "\n}\n", "watching");
    pin(has(watching, "const bool gm_spawned = !population_actors_.count(npc.actor_guid) && gm_spawn(npc);"),
        "watching asks opened_here of a queued GM spawn only", "!population_actors_.count(npc.actor_guid) && gm_spawn(npc)");
    pin(has(attacks, "const bool gm_spawned = !population_actors_.count(actor) && gm_spawn(*npc);"),
        "the contender filter keeps a queued GM spawn's fight to its spawner only", "!population_actors_.count(actor)");
    pin(has(attacks, "if (!population_actors_.count(to) && gm_spawn(*b)) {"),
        "the fight gate keeps a queued GM spawn's fight to its spawner only", "!population_actors_.count(to)");

    // ---- Leaving the world: a !despawn, the corpse's clock, a death with no loot roll --------------------------------
    const auto off = between(movement, "std::optional<std::string> GameServer::take_gm_spawn_off(const std::string& id) {", "\n}\n",
                             "take_gm_spawn_off");
    pin(has(off, "const bool placed = actor && population_actors_.count(actor);") &&
            has(off, "if (actor && !placed)") && has(off, "retire_placed_creature(actor, \"a GM's !despawn\");"),
        "a !despawn of a world-standing spawn closes it on every connection, once", "retire_placed_creature(actor");
    pin(off.find("retire_placed_creature(actor") < off.find("npc_combat_.forget(actor);"),
        "a world creature is retired before the queue path's own forget", "order");
    const auto forget = between(movement, "void GameServer::forget_gm_spawn(const std::string& id) {", "\n}\n", "forget_gm_spawn");
    pin(has(forget, "gm_spawn_book_.despawn(id);") && has(forget, "other.gm_spawned.erase(id);") &&
            has(forget, "other.last_spawned_monster.clear();"),
        "a GM spawn that leaves the world leaves the book and every connection's list", "forget_gm_spawn");
    const auto retire = between(population, "void GameServer::retire_population_corpse(uint64_t actor, const char* why) {", "\n}\n",
                                "retire_population_corpse");
    pin(has(retire, "if (entry->second.placement.id.rfind(\"gm-\", 0) == 0) forget_gm_spawn(entry->second.placement.id);"),
        "a GM spawn's corpse retired on its clock leaves the book", "forget_gm_spawn(");
    const auto death = between(population, "bool GameServer::note_population_death(uint64_t actor) {", "\n}\n", "note_population_death");
    const auto no_point = between(death, "if (!population_slots_.died(actor, died_at, respawn_seconds)) {", "return false;",
                                  "note_population_death's creature with no point");
    pin(has(no_point, "if (entry->second.placement.id.rfind(\"gm-\", 0) == 0) ensure_population_corpse(actor, died_at);"),
        "a GM spawn killed with no player's loot roll still leaves a corpse that goes", "ensure_population_corpse(");
    const auto lowers = between(population, "bool GameServer::population_lowers(const aoc::world::NpcPlacement& placement) {", "\n}\n",
                                "population_lowers");
    pin(has(lowers, "placement.id.rfind(\"gm-\", 0) == 0"), "a GM spawn's floor is never lowered on its first open",
        "rfind(\"gm-\", 0) == 0");

    // ---- The spawner disconnecting takes nothing from anyone else -----------------------------------------------------
    const auto leaving = between(server, "aoc::net::Departure GameServer::forget_connection_locked(", "\n}\n",
                                 "forget_connection_locked");
    pin(!has(leaving, "retire_placed_creature") && !has(leaving, "take_gm_spawn_off"),
        "a connection going leaves its world-standing spawns standing for everyone else", "forget_connection_locked");

    // ---- The commands ----------------------------------------------------------------------------------------------
    const auto boss = between(commands, "table.add({\"!boss\"", "const auto label =", "!boss's standing check");
    const auto world_boss = boss.find("if (population_actors_.count(actor)) { standing = &npc; break; }");
    const auto strike = boss.find("npc_combat_.strike(");
    pin(world_boss != npos && strike != npos && world_boss < strike,
        "a world-standing boss counts as standing while alive, and is never struck down as an orphan", "!boss");
    const auto all = between(commands, "table.add({\"!despawn\"", "std::string id;", "!despawn all");
    pin(has(all, "gm_spawn_book_.owned_by(cs.char_id.empty() ? client_key : cs.char_id)") &&
            all.find("gm_spawn_book_.owned_by(") < all.find("if (mine.empty())"),
        "!despawn all takes this character's world-standing spawns too, after a relog", "gm_spawn_book_.owned_by(");
    pin(has(commands, "\"Monster placed: \""), "!spawnmonster says a placed spawn opens for everyone", "Monster placed");

    // ---- A GM's move goes to every viewer -------------------------------------------------------------------------
    const auto helper = between(movement, "bool GameServer::send_npc_movement_with_watchers(", "\n}\n", "send_npc_movement_with_watchers");
    pin(has(helper, "if (&other != &cs && watching(other, npc))"), "a GM's move goes to everyone else who watches it",
        "watching(other, npc)");
    const auto walker = between(movement, "auto* cs = clients_.find(walker.client_key);", "\n}\n", "the !walk walker tick");
    pin(occurrences(walker, "send_npc_movement_with_watchers(*cs, walker.client_key,") == 3 &&
            !has(walker, "send_npc_movement(*cs"),
        "every update of a !walk goes to every viewer", "send_npc_movement_with_watchers(*cs");
    const auto nudge = between(console, "table.add({\"!nudge\"", "table.add({\"!walk\"", "!nudge");
    pin(has(nudge, "send_npc_movement_with_watchers(cs, client_key, *npc, yaw, 0, 0, how, &bits)") &&
            !has(nudge, "send_npc_movement(cs"),
        "a !nudge goes to every viewer", "send_npc_movement_with_watchers(cs");

    // It is part of the build.
    pin(has(cmake, "add_executable(test_gm_spawn_world_pins src/tests/test_gm_spawn_world_pins.cpp)"),
        "the pins are built", "test_gm_spawn_world_pins");
    std::printf("test_gm_spawn_world_pins: ok\n");
    return 0;
}
