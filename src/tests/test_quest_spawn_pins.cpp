// GameServer needs a live database, so these checks pin, at the call sites, what it does with the owner of a quest spawn (GitLab
// #46 round 5, step 4). A set the objective's bInstancedSpawns makes the character's own (world/quest_spawns.h) is that
// character's alone to meet: the horn that stands for them and nobody else, used by them and again by the next, and the Helot
// that is one actor each, opened to their connection only, noticing and hating only them, hit by their area casts only, and
// counted as a kill for them only. The rule is in world/quest_spawns.h and world/quest_spawn_actors.h, driven in
// test_quest_spawns and test_quest_spawn_actors; this test pins that every place that can show, use, hit or credit one of these
// asks it. A place that does not is the defect that makes one character's quest creature fight, or be hit by, another.
#include "source_pins.h"

namespace {

using namespace source_pins;

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto relay = without_comments(read_source(root / "src/net/game_server/quest_spawns.inl") + "\n" + read_source(root / "src/net/game_server/quest_spawns.cpp"));
    const auto sites = without_comments(read_source(root / "src/net/game_server/quest_objects.inl") + "\n" + read_source(root / "src/net/game_server/quest_objects.cpp"));
    const auto population = without_comments(read_source(root / "src/net/game_server/monster_population.cpp"));
    const auto attacks = without_comments(read_source(root / "src/net/game_server/npc_attacks.cpp"));
    const auto stories = without_comments(read_source(root / "src/net/game_server/story_quests.cpp"));
    const auto combat = without_comments(read_source(root / "src/features/combat/net/game_server_combat.cpp"));
    const auto inventory = without_comments(read_source(root / "src/features/inventory/net/game_server_inventory.cpp"));
    const auto guards = without_comments(read_source(root / "src/net/game_server/npc_guards.cpp"));
    const auto server = without_comments(read_source(root / "src/net/game_server/game_server.cpp"));
    const auto cmake = read_source(root / "CMakeLists.txt");

    // ---- Objects: present and used per character -------------------------------------------------------------------
    // A site has no presence flag of its own: whether the set stands it is asked of the component for the viewer, and a
    // server without the component stands none of the set's objects (as before the component was made).
    pin(!has(sites, "bool absent = false;") && !has(sites, ".absent"), "a site keeps no presence flag of its own", "absent");
    const auto absent = between(sites, "bool GameServer::quest_object_absent(", "\n}", "the presence of an object for a viewer");
    pin(has(absent, "quest_spawns_->stands_for(o, cs.char_id)") && has(absent, "o.spawned_by != 0") &&
            has(absent, "quest_object_clue_used(site, cs)"),
        "an object's presence is the component's answer for the viewer, or a commission clue they have used",
        "quest_spawns_->stands_for(o, cs.char_id)");

    // Its use is the character's own where the set is: a record of use for each character that has the set on, and the site's
    // own for the shared ones.
    pin(has(sites, "struct QuestObjectUsed {") && has(sites, "std::map<std::string, QuestObjectUsed> own;"),
        "a site keeps a record of use for each character whose set stands it", "QuestObjectUsed, site.own");
    const auto record = between(sites, "QuestObjectUsed& GameServer::quest_object_used(", "\n}", "the record of use a character meets");
    pin(has(record, "site.own.find(character)") && has(record, "site.used"),
        "a character meets its own record of use, else the site's", "site.own.find(character)");
    pin(has(sites, "const GameServer::QuestObjectUsed& GameServer::quest_object_used(const QuestObjectSite& site, const std::string& character) const {"),
        "the record of use is readable for a site that is const", "const QuestObjectUsed& quest_object_used(");

    // The world tick opens, keeps and closes an object for the viewer by their presence and their record of use.
    const auto tick = between(sites, "void GameServer::tick_quest_objects(", "\n}", "the world objects' tick");
    pin(has(tick, "const bool absent = quest_object_absent(site, cs);") &&
            has(tick, "const auto& used = quest_object_used(site, cs.char_id);"),
        "the world tick asks the viewer's presence and record of use", "quest_object_absent(site, cs)");
    pin(has(tick, "else if (absent) close.emplace_back(") &&
            has(tick, "aoc::world::quest_object_opens_for(sent, used.back_at.has_value(), absent, distance,") &&
            has(tick, "const bool gone = used.back_at && !used.close_at;"),
        "the world tick closes and opens by the viewer's presence and use", "absent / used.back_at");
    pin(has(tick, "quest_object_maps(site, cs, *viewer,") && has(tick, "refresh_quest_object_maps("),
        "the maps are the viewer's", "quest_object_maps(site, cs, *viewer,");
    const auto maps = between(sites, "aoc::net::QuestObjectMaps GameServer::quest_object_maps(", "\n}", "the viewer's maps");
    pin(has(maps, "const ClientState& cs") && has(maps, "const bool absent = quest_object_absent(site, cs);") &&
            has(maps, "!used.back_at && !absent"),
        "an input shows only while the object stands for the viewer and is not used by them", "quest_object_absent(site, cs)");

    // F, and the use under way, ask the same.
    const auto interact = between(sites, "bool GameServer::handle_quest_object_interact(", "refuse_quest_object(cs, client_key, who, site, callout, why);",
                                  "the F on an object");
    pin(has(interact, "const bool absent = quest_object_absent(site, cs);") &&
            has(interact, "const auto& used = quest_object_used(site, cs.char_id);") &&
            has(interact, "const bool gone = used.back_at.has_value() || absent;"),
        "F on an object is refused as gone by the viewer's presence and use", "const bool gone = used.back_at.has_value() || absent");
    const auto using_up = between(sites, "void GameServer::tick_quest_object_use(", "\n}", "a use under way");
    pin(has(using_up, "quest_object_absent(site, cs)") && has(using_up, "used.back_at || absent ||"),
        "a use under way is interrupted by the user's presence and use", "used.back_at || absent ||");

    // What a use sets goes on the user's record: the horn one character took is still there for the next.
    const auto finished = between(sites, "void GameServer::finish_quest_object_use(", "std::string said;", "the end of a use");
    pin(has(finished, "auto& used = quest_object_used(site, cs.char_id);") && has(finished, "used.close_at = now +") &&
            has(finished, "used.back_at = now +") && has(finished, "used.used_by = who;") && !has(finished, "site.back_at"),
        "a use is kept on the user's record", "auto& used = quest_object_used(site, cs.char_id);");

    // And it is settled for the character it belongs to: closed on that character's connections only, back on its own clock.
    const auto settle = between(sites, "void GameServer::settle_quest_objects(", "\n}", "the world's side of the objects");
    pin(has(settle, "for (auto& [character, used] : site.own) settle(site, i, used, character);") &&
            has(settle, "settle(site, i, site.used, std::string());") && has(settle, "c.char_id == character"),
        "a character's record of use is settled for that character's connections", "site.own");

    // The relay: a character's set stands or takes its site's record; the shared one is the component's answer alone.
    const auto object = between(relay, "void GameServer::quest_spawn_object(", "\n}", "the object a set stands");
    pin(has(object, "site.own.try_emplace(owner)") && has(object, "site.own.erase(owner)"),
        "a character's set gives and takes its site's record of use", "site.own.try_emplace(owner)");

    // ---- Creatures: one actor for each owner ------------------------------------------------------------------------
    pin(has(relay, "aoc::world::QuestSpawnActors quest_spawn_actors_;") && !has(relay, "std::map<std::pair<uint64_t, uint32_t>, uint64_t> quest_spawn_actors_;"),
        "the actors a set stood are kept by owner", "aoc::world::QuestSpawnActors quest_spawn_actors_;");
    const auto stand = between(relay, "void GameServer::quest_spawn_stand(", "void GameServer::quest_spawn_remove(", "the creature a set stands");
    pin(has(stand, "quest_spawn_actors_.find(owner, creature.spawn, creature.index)") &&
            has(stand, "if (population_actors_.count(*known) && npc && npc->alive())"),
        "a creature stands once for each owner", "quest_spawn_actors_.find(owner, creature.spawn, creature.index)");
    pin(has(stand, "quest_spawn_actors_.unbind(owner, creature.spawn, creature.index);") &&
            has(stand, "quest_spawn_actors_.bind(owner, creature.spawn, creature.index, actor);"),
        "a creature's actor is bound to its owner, and a dead one let go", "quest_spawn_actors_.bind(owner, ...)");
    // Its NetGUID block is made from a placement id that no other stand shares (`++quest_spawn_serial_`), so the actor one
    // character gets is never the actor of another.
    pin(has(stand, "placement.id = fmt::format(\"questspawn:{:x}:{}\", creature.spawn, ++quest_spawn_serial_);"),
        "every stand mints an actor of its own", "++quest_spawn_serial_");
    const auto remove = between(relay, "void GameServer::quest_spawn_remove(", "\n}", "the creature a set takes away");
    pin(has(remove, "quest_spawn_actors_.unbind(owner, creature.spawn, creature.index)") && has(remove, "retire_placed_creature("),
        "a set takes away its owner's creature, and that one alone", "quest_spawn_actors_.unbind(owner, ...)");

    // Opened to its owner's connection alone, in the one place a population view is made.
    const auto open_pass = between(population, "void GameServer::tick_monster_population() {", "\n}", "the population open pass");
    pin(has(open_pass, "const bool strangers = quest_spawn_actors_.any_owned();"),
        "the open pass asks the cheap question once", "const bool strangers = quest_spawn_actors_.any_owned();");
    pin(in_order(open_pass, "if (population_gate_closed_.count(actor)) continue;",
                 "if (strangers && !quest_spawn_actors_.visible_to(cs.char_id, actor)) continue;") &&
            in_order(open_pass, "if (strangers && !quest_spawn_actors_.visible_to(cs.char_id, actor)) continue;",
                     "auto& view = cs.population_views[actor];"),
        "a creature of another character's quest is not opened", "if (strangers && !quest_spawn_actors_.visible_to(...");
    pin(occurrences(population, "cs.population_views[") == 1, "a population view is made in one place", "cs.population_views[");

    // ---- Combat gate 1: a creature notices and hates its owner alone ------------------------------------------------
    const auto aggro = between(attacks, "void GameServer::tick_npc_attacks() {", "\n}", "a creature's notice and hate");
    pin(has(aggro, "std::vector<aoc::world::Contender> everyone;") && has(aggro, "npc_scan_candidates(everyone, actors);"),
        "the world's contenders are everyone's", "std::vector<aoc::world::Contender> everyone;");
    pin(in_order(aggro, "auto* npc = npc_combat().mutable_find(actor);",
                 "const auto& world = quest_spawn_contenders(actor, everyone, owner_only);") &&
            in_order(aggro, "const auto& world = quest_spawn_contenders(actor, everyone, owner_only);", "ground_unopened(*npc);"),
        "a creature looks at the contenders that are its to meet", "const auto& world = quest_spawn_contenders(");
    const auto contenders = between(relay, "GameServer::quest_spawn_contenders(", "\n}", "the contenders a creature may look at");
    pin(has(contenders, "quest_spawn_actors_.owner_of(actor)") && has(contenders, "client->char_id == *owner") &&
            has(contenders, "aoc::world::hate_connection(one.key)"),
        "an owned creature's contenders are its owner and its owner's pet", "client->char_id == *owner");

    // ---- Combat gate 2: an area hit gathers the creatures that are the caster's to meet ----------------------------
    const auto near_for = between(relay, "GameServer::creatures_near_for(", "\n}", "the creatures an area gathers");
    pin(has(near_for, "npc_combat_.nearby(") && has(near_for, "quest_spawn_actors_.visible_to(character, one.first)"),
        "an area gathers the creatures the caster may meet", "quest_spawn_actors_.visible_to(character, one.first)");
    const auto not_raw = [&](const std::string& text, const char* file) {
        pin(!has(text, "npc_combat().nearby(") && !has(text, "npc_combat_.nearby("),
            "no player's area hit gathers creatures without asking whose they are", file);
    };
    const auto npc_zone = between(combat, "void GameServer::land_creature_zone_tick(", "\n}",
                                  "an NPC field keeps quest ownership");
    auto player_combat = combat;
    player_combat.erase(player_combat.find(npc_zone), npc_zone.size());
    not_raw(player_combat, "player routes in game_server_combat.cpp");
    not_raw(inventory, "game_server_inventory.cpp");
    // The thirteen player gathers (land_sweep consolidated its two identical gathers into one single-pass
    // gather) plus Ball Lightning's per-step orb gather all name the caster's character.
    pin(occurrences(combat, "creatures_near_for(") == 13, "all thirteen player area gathers ask whose creatures they meet",
        "creatures_near_for(");
    pin(occurrences(combat, "creatures_near_for(cs.char_id,") + occurrences(combat, "creatures_near_for(tick.owner,") +
                occurrences(combat, "creatures_near_for(zone.owner(),") == 13,
        "each player gather names its character", "cs.char_id / tick.owner / zone.owner()");
    pin(occurrences(npc_zone, "npc_combat().nearby(") == 1,
        "the raw gather belongs only to the NPC field route", "one NPC field gather");
    const auto npc_recipients = between(npc_zone, "for (const auto& [actor, target] : npc_combat().nearby(",
                                        "land(actor, candidate, {target.x, target.y, target.z}, nullptr);",
                                        "NPC field creature recipients");
    pin(in_order(npc_recipients, "if (!quest_spawn_actors_.same_owner(source_actor, actor)) continue;",
                  "aoc::world::ZoneCandidate candidate;"),
        "NPC fields check shared or matching quest ownership before helpful or harmful creature contact",
        "NPC field same_owner before permissions");
    const auto player_recipients = between(npc_zone, "for (const auto& player : players) {", "for (const auto& pet : zone_pets()) {",
                                           "NPC field player recipients");
    pin(in_order(player_recipients, "if (!quest_spawn_actors_.visible_to(player.character, source_actor)) continue;",
                  "land(player.actor, candidate,"),
        "an owned NPC field reaches only its character", "NPC field player visibility");
    const auto pet_recipients = between(npc_zone, "for (const auto& pet : zone_pets()) {",
                                        "if (mount_stats_catalog().switches().area_hits)", "NPC field pet recipients");
    pin(has(pet_recipients, "const auto* owner = clients_.find(pet.key);") &&
            in_order(pet_recipients, "if (!owner || !quest_spawn_actors_.visible_to(owner->char_id, source_actor)) continue;",
                     "land(pet.actor, candidate,"),
        "NPC fields resolve the pet owner's current character before contact", "NPC field pet visibility");
    const auto mount_recipients = between(npc_zone, "for (const auto& mount : zone_companions()) {",
                                          "for (const auto& [actor, target] : npc_combat().nearby(", "NPC field mount recipients");
    pin(has(mount_recipients, "const auto* owner = clients_.find(mount.key);") &&
            in_order(mount_recipients, "if (!owner || !quest_spawn_actors_.visible_to(owner->char_id, source_actor)) continue;",
                     "land(mount.actor, candidate,"),
        "NPC fields resolve the mount owner's current character before contact", "NPC field mount visibility");
    pin(occurrences(inventory, "creatures_near_for(cs.char_id,") == 2, "a Summoner's pet gathers for its owner", "creatures_near_for(cs.char_id,");
    // The bounce of an effect among the creatures around one it struck is the struck one's owner's.
    const auto around = between(server, "std::vector<uint64_t> GameServer::EffectRelay::creatures_around(", "\n}",
                                "the creatures around a struck one");
    pin(has(around, "server.quest_spawn_actors_.owner_of(from)") && has(around, "server.creatures_near_for(character,") &&
            !has(around, ".nearby("),
        "an effect bounces among the creatures that are its target's owner's", "server.creatures_near_for(character,");

    // ---- The kill: credited to the owner of the creature alone ------------------------------------------------------
    const auto credit = between(stories, "void GameServer::credit_story_kill(", "auto* book = story_book(cs, state);", "a kill's story credit");
    pin(has(credit, "if (const auto* owner = quest_spawn_actors_.owner_of(actor); owner && *owner != state.identity.id) return;"),
        "a kill of another character's quest creature counts for no story quest",
        "quest_spawn_actors_.owner_of(actor); owner && *owner != state.identity.id");

    // ---- Combat gate 3: creature against creature -- a guard, a wild creature or a friend does not meet an owned one -------
    // Our rule (#46 round 6, user 2026-10-27; no retail citation): a creature one character owns is fought by that
    // character and their pet alone, even by a guard that would help the owner.
    const auto consider = between(guards, "const auto consider = [&](uint64_t other_actor) {", "};\n    if (fighter) {",
                                  "notice_npcs' gather of creatures");
    pin(in_order(consider, "if (!quest_spawn_actors_.same_owner(actor, other_actor)) return;", "npc_aggro_.add_hate("),
        "a creature notices only the creatures of its own owner (or a shared one if it is shared)",
        "quest_spawn_actors_.same_owner(actor, other_actor)");
    const auto protect = between(guards, "void GameServer::protect_struck_player(", "\n}", "the protectors of a struck player");
    pin(in_order(protect, "!quest_spawn_actors_.same_owner(guard, attacker.actor_guid)", "npc_aggro_.add_hate("),
        "a guard protecting a player takes on only an attacker of its own owner", "same_owner(guard, attacker.actor_guid)");
    const auto allowed = between(attacks, "const aoc::world::SocialAllowed allowed = [&](", "const auto& sight_rules",
                                 "whom a creature may join against");
    pin(in_order(allowed, "if (!quest_spawn_actors_.same_owner(from, to)) return false;", "return npc_friends("),
        "a friend joins only the fight of a creature of its own owner", "same_owner(from, to)");
    pin(has(allowed, "quest_spawn_actors_.same_owner(to, *other)") &&
            has(allowed, "quest_spawn_actors_.visible_to(client->char_id, to)") &&
            in_order(allowed, "quest_spawn_actors_.visible_to(client->char_id, to)", "return npc_friends("),
        "a friend joins a fight against a creature of its owner, or a player who may meet it, alone",
        "same_owner(to, *other) / visible_to(client->char_id, to)");
    const auto cast_near = between(server, "std::vector<aoc::net::CastTarget> GameServer::CastRelay::creatures_near(", "\n}",
                                   "the bot's creature list");
    pin(has(cast_near, "server.quest_spawn_actors_.visible_to(cs->char_id, actor)"),
        "the bot's creature list leaves out another character's quest creature",
        "server.quest_spawn_actors_.visible_to(cs->char_id, actor)");

    // ---- Logout: a character's sets and actors are dropped ---------------------------------------------------------
    const auto forget = between(relay, "void GameServer::quest_spawns_forget_character(", "\n}", "the sets a departing character leaves");
    pin(has(forget, "quest_spawns_->drop_owner(character)"), "a departing character's sets are dropped", "drop_owner(character)");
    const auto leaving = between(server, "aoc::net::Departure GameServer::forget_connection_locked(", "return leaving;",
                                 "the departure of a connection");
    pin(in_order(leaving, "auto leaving = aoc::net::forget_connection(", "quest_spawns_forget_character(leaving.character_id);"),
        "every departure drops the character's sets, after the character is out of the world",
        "quest_spawns_forget_character(leaving.character_id);");

    // An abandoned quest has the character's own sets forget what they stood (#46 round 7), so a retaken Glyphs stands its
    // ambush anew; the sets stay on.
    const auto abandon = between(stories, "bool GameServer::abandon_story_quest(", "\n}", "the abandon of a story quest");
    pin(has(abandon, "quest_spawns_->forget_stood(state->identity.id, *def)") &&
            !has(abandon, "quest_spawns_->deactivate"),
        "an abandoned quest has its character's sets forget what they stood, and leaves them on", "quest_spawns_->forget_stood(");

    // A reset forgets the quest as if never taken, so its sets forget what they stood too (#46 round 7): a GM who resets
    // The Glyphs after its ambush stood and died, and retakes it, gets the ambush again. Both branches: one quest, and all.
    const auto quest_command = between(stories, "if (verb == \"reset\") {", "if (verb == \"where\") {", "the !quest reset command");
    const auto reset_all = between(quest_command, "== \"all\") {", "const auto* quest = pick(what);", "!quest reset all");
    const auto reset_one = between(quest_command, "const auto* quest = pick(what);", "forgotten (its variables stay", "!quest reset <name>");
    pin(has(reset_all, "for (const auto quest : known)") && has(reset_all, "quest_spawns_->forget_stood(state->identity.id, *q)") && !has(reset_all, "quest_spawns_->deactivate"),
        "!quest reset all has every known quest's sets forget what they stood", "quest_spawns_->forget_stood(");
    pin(has(reset_one, "quest_spawns_->forget_stood(state->identity.id, *quest)") &&
            !has(reset_one, "quest_spawns_->deactivate"),
        "!quest reset <name> has the quest's sets forget what they stood", "quest_spawns_->forget_stood(");

    // The population pass finishes an open it began, the traveller tended or not: the away test has the same exemption as the
    // corpses' (a half-open view dropped with no close leaves the client holding the channel).
    pin(has(open_pass, "if (quest_pawn_away(actor) && !cs.population_views.count(actor)) continue;"),
        "a tended traveller's open that began is finished", "quest_pawn_away(actor) && !cs.population_views.count(actor)");

    // A tended traveller's refusal says nothing about who tended it: the record is shared, so a player who never touched the
    // traveller meets it during the close delay or the dialogue hold (#46 round 7).
    pin(has(sites, "\"Someone has already tended to them.\"") && has(sites, "\" (tended by \" + used.used_by + \", leaving)\"") &&
            !has(sites, "You have already tended to them.") && !has(sites, "tended by them already"),
        "a tended traveller's refusal is true for a player who never touched it", "Someone has already tended to them.");

    // It is part of the build.
    pin(has(cmake, "src/world/quest_spawn_actors.cpp"), "the component is built", "src/world/quest_spawn_actors.cpp");
    return 0;
}
