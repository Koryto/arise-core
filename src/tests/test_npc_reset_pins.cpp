// GameServer needs a live database, so the half of a creature's reset that lives
// in it is pinned at the call sites, the way test_class_pass_pins pins its
// guards; the half in the components is driven by test_npc_fight_course,
// test_npc_leash, test_npc_aggro and test_npc_reset_triggers. A creature goes
// home when the people it fights are gone, and what takes a person off its hate
// map is the server's:
//
//  * dies: `settle_player_death` (a keepalive of a dead player) and
//    `settle_unstuck` (General_Unstuck's own death) call
//    `NpcAggro::forget_player`; the combat tick's `contender_of` reports a
//    corpse as not alive before either has run.
//  * logs out or leaves the world: `forget_connection_locked` hands the key to
//    `aoc::net::forget_connection`, which takes it off every map and erases the
//    client, so the tick's world no longer lists it. test_connection_teardown
//    drives that function.
//  * moves away, a teleport included: the tick reads the client's live
//    `position_current`, and the leash, which is distance, decides
//    (docs/creature-leash.md). Nothing here is written for a teleport: it has no
//    rule of its own on develop (net/emberspring_service.cpp, `teleport_player`
//    writes the position and tells the trade service, nothing else).
//  * the creature itself: `read_fight`'s answer is acted on by the combat
//    tick's switch -- the walk to the leash point, or home -- and the arrival
//    forgets the leash and, by default, the hate map.
#undef NDEBUG
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

namespace {

// A working tree may carry CRLF where the index has LF: the slices below span
// lines, so the carriage returns go.
std::string read_source(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    assert(input);
    std::ostringstream contents;
    contents << input.rdbuf();
    std::string text = contents.str();
    std::string out;
    out.reserve(text.size());
    for (const char c : text)
        if (c != '\r') out.push_back(c);
    return out;
}

std::string_view between(std::string_view source, std::string_view first, std::string_view last) {
    const auto begin = source.find(first);
    assert(begin != std::string_view::npos);
    const auto end = source.find(last, begin);
    assert(end != std::string_view::npos);
    return source.substr(begin, end - begin);
}

bool has(std::string_view slice, std::string_view text) { return slice.find(text) != std::string_view::npos; }

// `first` is in `slice` and `second` comes after it.
bool in_order(std::string_view slice, std::string_view first, std::string_view second) {
    const auto at = slice.find(first);
    return at != std::string_view::npos && slice.find(second, at + first.size()) != std::string_view::npos;
}

// A function's body ends at a closing brace in column 0; a slice that holds
// none lies inside one function.
bool inside_one_function(std::string_view slice) { return !has(slice, "\n}"); }

}  // namespace

int main() {
    const std::filesystem::path root = AOC_REPO_ROOT;
    const auto server = read_source(root / "src/net/game_server/game_server.cpp");
    const auto teardown = read_source(root / "src/net/connection/connection_teardown.cpp");
    const auto attacks = read_source(root / "src/net/game_server/npc_attacks.cpp");
    const auto movement = read_source(root / "src/net/game_server/npc_movement.cpp");
    const auto population = read_source(root / "src/net/game_server/monster_population.cpp");

    // A new root/stun stops an existing chase on this combat pass, even between the coarser path/ground steps. Checking
    // the cadence first would leave the client's previous velocity running until the next update period.
    const auto movement_tick = between(movement, "void GameServer::tick_npc_movement() {", "const auto step = aoc::world::step_walk_path(");
    assert(inside_one_function(movement_tick));
    const auto held = between(movement_tick, "if (!(scale > 0)) {", "walker.held = false;");
    assert(in_order(held, "if (!walker.held)", "send_npc_movement_to_watchers("));
    assert(in_order(held, "send_npc_movement_to_watchers(", "set_npc_moving(actor, false);"));
    assert(in_order(held, "walker.last_step = now;", "continue;"));
    assert(in_order(movement_tick, "fight_walk_scale(walker, *npc, now)", "if (!(scale > 0)) {"));
    assert(in_order(movement_tick, "walker.held = false;", "now - walker.last_step < kWalkStepEvery"));
    assert(in_order(movement_tick, "now - walker.last_step < kWalkStepEvery", "const double dt ="));
    // A population creature's update asks only the connections within one and a half close radii of its placement
    // (the radius tick_monster_population closes it at), off a list that is built again whenever a connection comes or
    // goes; any other creature still asks every connection.
    const auto watchers = between(movement, "void GameServer::send_npc_movement_to_watchers(", "\n}");
    assert(in_order(watchers, "if (population == population_actors_.end()) {", "for (auto& [client_key, cs] : clients_)"));
    assert(watchers.find("population_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale * 1.5") != std::string::npos);
    assert(in_order(watchers, "within_radius(population->second.placement, viewer.at, beyond)", "if (watching(*viewer.cs, npc))"));
    assert(in_order(watchers, "within_radius(now_at, viewer.at, beyond)", "if (watching(*viewer.cs, npc))"));
    // A creature's view is not closed while it hates the viewer: it chases and swings only at a target that watches it,
    // so one pulled past its placement's close radius stood frozen with the player still in combat (#1032).
    const auto population_pass = between(population, "void GameServer::tick_monster_population() {",
                                         "if (!room) continue;");
    assert(in_order(population_pass, "MonsterPopulation::kCloseRadiusScale) ||", "population_hates_viewer(it->first, client_key) ||"));
    assert(in_order(population_pass, "population_hates_viewer(it->first, client_key) ||", "send_channel_close(cs, cs.addr, client_key, channel, CloseKept::Kept)"));
    // A creature's NPC gather asks the fighters near it, by the cells the scan grid files them under, with room for
    // how far they can have gone since; the build files every fighter it lists.
    const auto guards = read_source(root / "src/net/game_server/npc_guards.cpp");
    assert(has(between(guards, "void GameServer::notice_npcs(", "void GameServer::protect_noticed_players("), "nearby_npc_combatants(npc.x, npc.y, gather, consider);"));
    const auto grid_build = between(attacks, "void GameServer::ensure_npc_scan_grid(", "\n}");
    assert(in_order(grid_build, "grid.fighters.push_back(actor);", "grid.npc_combat_cells[npc_combat_cell(npc.x, npc.y)].push_back(actor);"));
    const auto attacks_inl = read_source(root / "src/net/game_server/npc_attacks.inl");
    assert(has(between(attacks_inl, "void nearby_npc_combatants(", "\n}"), "const double r = radius_cm + kNpcCombatDriftCm;"));
    const auto viewers = between(movement, "const std::vector<GameServer::MoveViewer>& GameServer::move_viewers() {", "\n}");
    assert(viewers.find("clients_.erasures() == move_viewers_erasures_ && clients_.size() == move_viewers_size_") !=
           std::string::npos);
    assert(in_order(movement_tick, "now - walker.last_step < kWalkStepEvery", "detour_walk_around_walls(*npc, ahead);"));

    // ---- A player dies: off every creature's map at once
    //
    // Not at the creature's next scanning prune (docs/game/threat.md 5): the
    // keepalive that settles the death takes the player off every map, so
    // whoever was next on the map is the target on the next combat tick.
    const auto death = between(server, "void GameServer::settle_player_death(",
                               "if (state->dead) npc_aggro_.forget_player(client_key);");
    assert(inside_one_function(death));
    assert(has(death, "auto state = seat();"));
    // The death is General_Unstuck's own too: health to nothing, off the maps,
    // then the same settle.
    const auto unstuck = between(server, "void GameServer::settle_unstuck(", "settle_player_death(cs, addr, client_key);");
    assert(inside_one_function(unstuck));
    assert(in_order(unstuck, "character_states_.set_current(state->identity.id, aoc::world::Vital::Health, 0.0f);",
                    "npc_aggro_.forget_player(client_key);"));

    // The creature's own tick may come before either: a corpse is not alive in
    // the world it reads, and `choose` drops it and picks the next one at once.
    const auto contender = between(attacks, "aoc::world::Contender GameServer::contender_of(", "one.floor_cm = ground.floor_cm;");
    assert(inside_one_function(contender));
    assert(has(contender, "character_states_.read(key, [](const auto& c) { return !c.dead(); }).value_or(false);"));
    assert(has(contender, "alive && !cs.player_death.shown_dead()"));
    // Where they stand is the client's live position -- what a walk out of
    // range, and a teleport, change.
    assert(has(contender, "const auto& at = *cs.position_current;"));

    // ---- A player logs out or leaves the world
    const auto departure = between(teardown, "Departure forget_connection(", "return out;");
    assert(inside_one_function(departure));
    assert(in_order(departure, "aggro.forget_player(key);", "if (erase) {"));
    assert(in_order(departure, "if (erase) {", "clients.erase(key);"));
    const auto locked = between(server, "aoc::net::Departure GameServer::forget_connection_locked(",
                                "npc_aggro_, native_pc_allocator_, key, erase);");
    assert(inside_one_function(locked));
    assert(has(locked, "auto leaving = aoc::net::forget_connection(clients_, character_states_, character_effects_,"));

    // The world every creature reads is the clients that are there: one that
    // was erased is not in it, and one with no position yet is not either.
    // (Each creature then reads the part of it that is its to meet: a character's own quest creature, its owner alone,
    // `quest_spawn_contenders`.)
    const auto world = between(attacks, "// Everyone in the world, built once and asked of every creature",
                               "everyone.push_back(contender_of(cs, client_key, now));");
    assert(inside_one_function(world));
    assert(has(world, "for (auto& [client_key, cs] : clients_) {"));
    assert(has(world, "if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;"));

    // ---- The creature acts on what `read_fight` answers
    //
    // The class's own LeashDistance and the tree's delay go in; the answer
    // comes out as a walk to the leash point (committed), a stand (the delay
    // still running over an emptied map), a fight, or the walk home of a fight
    // nobody was ever on the map of.
    const auto course = between(attacks, "const auto leash = aoc::world::leash_rule(intelligence.leash_distance_cm,",
                                "case aoc::world::FightCourse::Fight:");
    assert(inside_one_function(course));
    assert(has(course, "const auto read = aoc::world::read_fight(npc_aggro_, npc_leash_, actor, intelligence,"));
    assert(has(course, "npc->x, npc->y, npc->z, contenders, now, scanning,"));
    assert(has(course, "starts_any, perceives, leash.delay_seconds, read_options);"));
    assert(in_order(course, "case aoc::world::FightCourse::Leash:", "if (!movement_locked) walk_to_leash_point(*npc);"));
    assert(in_order(course, "if (!movement_locked) walk_to_leash_point(*npc);",
                    "case aoc::world::FightCourse::WalkHome:"));
    // An entry that never held anybody is dropped before the creature's stroll is yielded: an idle wanderer that noticed a
    // player it could not see keeps walking, and a real fight's walk home is the case below, unchanged.
    // ... and only for a creature the ambient walk has registered: any other creature's never-held entry falls through to
    // the WalkHome case below, which is what it did before the walk existed.
    assert(has(course, "if (read.never_held && ambient_walk_.state(actor)) {"));
    assert(!has(course, "if (read.never_held) {"));
    assert(in_order(course, "if (read.never_held && ambient_walk_.state(actor)) {", "npc_aggro_.forget(actor);"));
    assert(in_order(course, "npc_aggro_.forget(actor);", "continue;"));
    assert(in_order(course, "if (read.never_held && ambient_walk_.state(actor)) {", "ambient_walk_.yield(npc->actor_guid);"));
    assert(in_order(course, "ambient_walk_.yield(npc->actor_guid);", "case aoc::world::FightCourse::WalkHome:"));
    assert(in_order(course, "case aoc::world::FightCourse::WalkHome:", "npc_aggro_.forget(actor);"));
    assert(in_order(course, "npc_aggro_.forget(actor);", "walk_home(*npc);"));
    assert(in_order(course, "walk_home(*npc);", "case aoc::world::FightCourse::Stand:"));
    assert(in_order(course, "case aoc::world::FightCourse::Stand:", "stop_chase(*npc);"));

    // The walk to the point the fight began at, and the arrival: the leash is
    // forgotten, and with it -- unless the tree's reset keeps hate -- the map,
    // so the next fight is a new one.
    const auto walk = between(movement, "void GameServer::walk_to_leash_point(const aoc::world::NpcCombatant& npc) {",
                              "const auto* plan = npc_plan(npc);");
    assert(inside_one_function(walk));
    assert(has(walk, "const auto* point = npc_leash_.point(npc.actor_guid);"));
    assert(has(walk, "switch (npc_leash_.cause(npc.actor_guid)) {"));
    const auto arrival = between(movement, "void GameServer::arrive_at_leash_point(const aoc::world::NpcCombatant& npc) {",
                                 "npc_evade_.forget(npc.actor_guid);");
    assert(inside_one_function(arrival));
    assert(has(arrival, "const bool clear_hate = !plan || !plan->reset || plan->reset->clear_hate;"));
    assert(in_order(arrival, "npc_leash_.forget(npc.actor_guid);", "if (clear_hate) {"));
    assert(in_order(arrival, "if (clear_hate) {", "npc_aggro_.forget(npc.actor_guid);"));
    // Both ways a leash walk ends -- it arrived, or it could not go on -- reach the arrival.
    assert(has(movement, "if (walker.leash) arrive_at_leash_point(npc);"));
    assert(has(movement, "if (walker.leash) arrive_at_leash_point(*npc);"));
    // A walk home that is not a leash's drops the leash it was measured for.
    const auto home = between(movement, "void GameServer::walk_home(const aoc::world::NpcCombatant& npc) {",
                              "const auto it = npc_walkers_.find(npc.actor_guid);");
    assert(inside_one_function(home));
    assert(has(home, "npc_leash_.forget(npc.actor_guid);"));

    // An ambient walk (AmbientWalkService, a stroll out of combat) gives way to every walk and fight: chase, lunge, walk
    // home and leash all return while another walker runs, and the tick would treat an unknown walker as a GM's `!walk`.
    // Each takes the creature from the stroll before it reads the walker map.
    assert(in_order(movement, "ambient_walk_.yield(npc.actor_guid);\n    // Round what stands in the way", "nav_chase_plan(npc, who, stop)"));
    const auto walk_home_slice = between(movement, "void GameServer::walk_home(const aoc::world::NpcCombatant& npc) {",
                                         "!aoc::world::LeashReturnPolicy::may_preempt_for_return(");
    assert(has(walk_home_slice, "ambient_walk_.yield(npc.actor_guid);"));
    assert(in_order(walk_home_slice, "ambient_walk_.yield(npc.actor_guid);", "npc_walkers_.find(npc.actor_guid)"));
    const auto leash_slice = between(movement, "void GameServer::walk_to_leash_point(const aoc::world::NpcCombatant& npc) {",
                                     "if (it != npc_walkers_.end() && it->second.leash) return;");
    // The leash walk does not yield: the combat tick below did, before it switched on the course.
    assert(!has(leash_slice, "ambient_walk_.yield("));
    const auto lunge_slice = between(movement, "void GameServer::lunge(const aoc::world::NpcCombatant& npc,",
                                     "const auto now = std::chrono::steady_clock::now();");
    assert(has(lunge_slice, "ambient_walk_.yield(npc.actor_guid);"));
    assert(has(movement, "double max_stand_off_cm) {\n    ambient_walk_.yield(npc.actor_guid);"));
    // The combat tick yields it before it acts on the course.
    assert(in_order(attacks, "ambient_walk_.yield(npc->actor_guid);", "switch (read.course)"));
    // Registered where a connection opens a creature, forgotten where it dies or despawns.
    assert(has(population, "ambient_creature_opened(*npc, entry.placement);"));
    assert(has(population, "ambient_walk_.forget(actor);"));
    assert(has(attacks, "ambient_walk_.forget(actor);"));
    // A creature a player can talk to is never registered: it stands at its open, before the catalog is asked (no source says
    // retail's keeps walking in a dialogue, and `distance_to_trader` closes the window, dialogue.inl). Lionguard Huttle.
    const auto opened = between(movement, "void GameServer::ambient_creature_opened(", "ambient_walk_.begin(actor");
    assert(in_order(opened, "if (placement.interactable) return;", "ambient_catalog().resolve("));
    assert(in_order(opened, "ambient_catalog().resolve(placement.spawn_record,", "if (!plan.walks) return;"));
    // Its open counts it as watched at once: the views are gathered at most every 100 ms (`npc_watched_lately`), and a set
    // gathered before this open would drop the stroll at the next sweep.
    assert(in_order(between(movement, "void GameServer::ambient_creature_opened(", "\n}"), "ambient_walk_.begin(actor",
                    "watched_population_.insert(actor);"));
    // The sweep is the service's (test_ambient_walk drives every branch of it, test_creature_cost the none-registered one);
    // the world's tick only hands it the time, every 100 ms rather than every pass, refreshing route-nearby patrols first.
    const auto ambient_tick = between(movement, "void GameServer::tick_ambient_walks() {", "\n}");
    assert(in_order(ambient_tick, "if (now < ambient_sweep_due_) return;", "refresh_patrol_route_activity(now);"));
    assert(in_order(ambient_tick, "refresh_patrol_route_activity(now);", "ambient_walk_.sweep(ambient_now_s());"));
    const auto movement_inl_early = read_source(root / "src/net/game_server/npc_movement.inl");
    assert(has(between(movement_inl_early, "bool watched(uint64_t creature) override {", "\n    }"),
               "server.patrol_route_active(creature)"));
    assert(!has(movement, "yield_ambient"));
    // Handle 67: an ambient walker sends it on every moving update like every other walk, and 0 on its stop. Retail's is
    // change-only; ours deliberately is not, because a late open and an unreliable start would slide
    // (docs/replicated-movement.md "Handle 67 is half of `Moving`").
    assert(!has(movement, "omit_gait") && !has(movement, "gait_sent"));
    assert(has(movement, "const uint8_t movement_input = (vx != 0.0 || vy != 0.0) ? 1 : 0;"));
    // A dead creature's walker is the movement tick's, which sends the reliable stop; the service cancels the leg of a living,
    // unwatched one only (test_ambient_walk), and the sink erases only an ambient walker.
    const auto cancel = between(movement, "std::size_t GameServer::ambient_cancel_leg(uint64_t actor) {", "\n}");
    assert(has(cancel, "!it->second.ambient) return 0;"));
    // ... and says how many points it had not reached, the one it was walking to included: the path behind it and one.
    // A walker's path also holds the navmesh's corners, so the chain points left are capped at the chain's length.
    assert(has(cancel, "const std::size_t queued = std::min(it->second.path.size(), it->second.ambient_chain - 1);"));
    assert(has(cancel, "const std::size_t left = queued + 1;") && has(cancel, "return left;"));
    // A patrol starts where the creature stands, not at its spawn: the open passes the creature's own position (a patrol reads its
    // x and y; a wander's first check starts at `standing`, below).
    assert(has(movement, "ambient_walk_.begin(actor, plan, pivot, ambient_standing(npc), ambient_now_s())"));
    // A wander's waypoints are built a few tries a sweep, not in `begin` (#46, E4): the service is constructed with a clock it tells
    // the sweep's 4 ms by, and `ambient_now_s` reads the steady clock; the service reads none of its own. Without a clock a sweep
    // builds every route it starts.
    // The service member and the sink are members the .inl keeps; `ambient_now_s` and `ambient_standing` are bodies in the .cpp.
    const auto movement_inl = read_source(root / "src/net/game_server/npc_movement.inl");
    const auto service_member = between(movement_inl, "aoc::world::AmbientWalkService ambient_walk_{", "};");
    assert(has(service_member, "ambient_sink_, kAmbientSeed, ") && has(service_member, "ambient_now_s"));
    const auto now_s = between(movement, "double GameServer::ambient_now_s() {", "\n}");
    assert(has(now_s, "std::chrono::steady_clock::now()"));
    const auto standing = between(movement, "aoc::world::AmbientPoint GameServer::ambient_standing(", "\n}");
    assert(has(standing, "aoc::world::AmbientPoint{npc.x, npc.y, npc.z - aoc::world::standing_height_of(npc.monster_definition)}"));
    const auto sink_standing = between(movement_inl, "std::optional<aoc::world::AmbientPoint> standing(uint64_t creature) override {", "\n    }");
    assert(has(sink_standing, "return server.ambient_standing(*npc);"));
    // A walk that ends tells the service how many of its points were still queued, read before the walker goes: stuck, and
    // arrived (0 there: only the last leg stops).
    const auto stuck = between(movement, "if (ground.stuck && walker.ambient) {", "continue;");
    assert(in_order(stuck, "const std::size_t queued = std::min(walker.path.size(), walker.ambient_chain - 1);", "npc_walkers_.erase(it)"));
    assert(has(stuck, "ambient_walk_.leg_ended(actor, false, ambient_now_s(), queued);"));
    const auto arrived = between(movement, "if (walker.ambient) {\n                spdlog::debug", "continue;");
    assert(in_order(arrived, "const std::size_t queued = std::min(walker.path.size(), walker.ambient_chain - 1);", "npc_walkers_.erase(it)"));
    assert(has(arrived, "ambient_walk_.leg_ended(actor, step.arrived, ambient_now_s(), queued);"));
    // A chain's points after the first are the walker's path, and the arrival is the last one's only.
    const auto leg = between(movement, "void GameServer::ambient_start_leg(uint64_t actor,", "\n}");
    // ... behind the navmesh's corners, which come first (the route: corners, then the chain), and the chain's length is kept.
    assert(has(leg, "for (std::size_t i = 1; i < route.size(); ++i) walker.path.push_back({route[i].x, route[i].y, npc->z});"));
    assert(has(leg, "walker.ambient_chain = points.size();"));
    assert(in_order(leg, "for (const auto& corner : nav_leg.corners) route.push_back(", "route.insert(route.end(), points.begin(), points.end());"));
    // One search a chain: the creature to the first point; NoWay is a failed leg, Off and a clear ray the straight one.
    assert(has(leg, "ambient_nav_leg(*npc, target)") && has(leg, "nav_leg.way == aoc::world::NavWay::NoWay"));
    // ... for a patrol only: a wander's leg is the straight one (the sink is told which it is).
    assert(has(leg, "patrol ? ambient_nav_leg(*npc, target) : aoc::world::NavPlan{}"));
    assert(in_order(leg, "nav_leg.way == aoc::world::NavWay::NoWay", "ambient_walk_.leg_ended(actor, false, ambient_now_s(), points.size() - 1);"));
    assert(has(leg, "walker.final_stop_short_cm = std::max(0.0, arrival_cm);"));
    // The walk's time budget scales with the chain, and a patrol's leg is a chain: twice its time at its speed plus the slack (ground slides lose distance
    // that is never refunded); a blocked walk ends through step_got_nowhere, not through the clock.
    assert(has(leg, "constexpr double kLegTimeFactor = 2.0;"));
    // ... and the slack is one constant the path check and `collision_probe --legs` read as well (#46, R1): `aoc::world::kLegSlackS`,
    // defined once in world/ambient_ground_check.h, not a local of the leg, not a member of the server and not a literal 1.0 in the probe.
    assert(!has(movement, "constexpr double kLegSlackS") && !has(leg, "constexpr double kLegSlackS"));
    assert(has(read_source(root / "src/world/ambient_ground_check.h"), "inline constexpr double kLegSlackS = 1.0;"));
    assert(has(leg, "const double seconds = (patrol || route.size() > 1 ? kLegTimeFactor : 1.0) * length / speed_cm_s + aoc::world::kLegSlackS;"));
    const auto probe_source = read_source(root / "src/tools/collision_probe.cpp");
    assert(has(probe_source, "std::hypot(x1 - x, y1 - y) / speed + aoc::world::kLegSlackS, arrival)") &&
           !has(probe_source, "/ speed + 1.0"));
    // The words a stopped walk is logged with are one function too (#46: `collision_probe --legs` had its own copy of the switch):
    // `aoc::world::ground_stop_words`, which the server's two log lines and the probe all call; neither keeps a switch of its own.
    assert(!has(movement, "GameServer::ground_stop_words(") && !has(movement_inl, "std::string ground_stop_words(") &&
           !has(movement, "case Stop::Ledge:"));
    assert(!has(probe_source, "case Stop::Ledge:") && !has(probe_source, "a ledge (no floor a step down)"));
    assert(has(movement, "[Movement] {} is stopped by {} at") &&
           has(movement, "aoc::world::ground_stop_words(ground.stop, ground.mesh, structures()), npc->x, npc->y, npc->z,"));
    assert(has(movement, "\"{} was stopped by {} after {:.1f} m, at ({:.1f}, {:.1f}, {:.1f}) m.\", npc->id,\n"
                         "                aoc::world::ground_stop_words(ground.stop, ground.mesh, structures()),"));
    assert(has(probe_source, "aoc::world::ground_stop_words(walked.stop, walked.mesh, structures)"));
    // A leg refused at its first step sends nothing moving, and a failed one moves on.
    assert(in_order(movement, "if (!ambient_leg_open(*npc, route.front(), speed_cm_s)) {", "start_walker(*npc, first.x, first.y"));
    // The path check asks the navmesh and the ground; an in-place respawn registers the creature again. The sink hands the check
    // the plan of the creature it asks for, and the check's end spot back as it is. (The sink is the .inl's; the bodies are the .cpp's.)
    assert(has(movement_inl, "return server.ambient_path_clear(creature, from, to, plan);"));
    const auto path_clear = between(movement, "GameServer::ambient_path_clear(uint64_t actor", "float GameServer::ambient_check_move_speed(");
    const auto leg_walk = between(movement, "GameServer::ambient_leg_walk(const aoc::world::NpcCombatant& npc", "bool GameServer::ambient_leg_open(");
    assert(has(leg_walk, "aoc::world::AmbientGroundCheck check(nav_mesh(), world_ground(), rule.slide, rule.enabled && ground_dry_run)"));
    // ... walking the leg as the walker will (#46, R1): the stride is run speed x the plan's multiplier x the creature's MoveSpeedMult
    // x `NpcWalk::kUpdatePeriod` (`Pace::of_walker`), the arrival the plan's, the time budget the leg's length at that speed plus
    // `aoc::world::kLegSlackS` (the stride cap), the feet placed at every stride (no `place_first_only`), and the end spot returned.
    assert(has(path_clear, "const double speed_cm_s = run_speed(*npc) * plan.speed_multiplier;"));
    assert(has(path_clear, "const double seconds = speed_cm_s > 0 ? length / speed_cm_s + aoc::world::kLegSlackS : 0.0;"));
    assert(has(path_clear, "aoc::world::AmbientGroundCheck::Pace::of_walker(speed_cm_s, ambient_check_move_speed(*npc), seconds,"));
    assert(has(path_clear, "plan.arrival_cm)"));
    assert(has(leg_walk, "check.walk({from.x, from.y, feet}, {to.x, to.y}, npc_agent(npc), nav_agent_of(npc), !on_node_platform(npc),"));
    assert(has(leg_walk, "return aoc::world::AmbientPoint{walked.end->x, walked.end->y, walked.end->z};"));
    assert(!has(path_clear, "kGroundProbeCm") && !has(leg_walk, "kGroundProbeCm") && !has(leg_walk, "nav.raycast("));
    // ... with the creature's MoveSpeedMult read once for the run of checks one generation asks, not once a check (it builds the whole stat sheet).
    const auto check_speed = between(movement, "float GameServer::ambient_check_move_speed(", "\n}");
    assert(has(movement_inl, "aoc::world::MoveSpeedMemo ambient_check_speed_;"));
    assert(has(check_speed, "ambient_check_speed_.find(npc)") && has(check_speed, "ambient_check_speed_.remember(npc, speed)") &&
           has(check_speed, "move_speed_mult_base(npc)"));
    assert(!has(path_clear, "move_speed_mult_base("));
    // ... kept for the creature's stat inputs, not its guid: a reroll puts a new class, level and rank under the same actor
    // (#46, `MoveSpeedMemo`; test_move_speed_memo drives the memo). So the memo is asked with the creature, not its guid.
    assert(!has(check_speed, "actor_guid"));
    // The walker's step on the ground and the leg-open test take their strides through `ground_stride`, the function the dry run of a
    // leg takes its own through: the floor handed on from the last stride, the step and the stuck rule are one.
    const auto walker_step = between(movement, "GroundOutcome GameServer::ground_walker_step(", "/// A walk home or a leash walk the ground has held");
    assert(has(walker_step, "aoc::world::ground_stride(world_ground(), from_x, from_y, npc.z - standing, to_x, to_y,"));
    assert(in_order(walker_step, "still_there ? &*walker.floor : nullptr", "walker.floor.reset();"));
    assert(has(walker_step, "out.stuck = stride.stuck;"));
    assert(!has(walker_step, "step_creature(") && !has(walker_step, "step_got_nowhere("));
    // ... and so is the walker's stride over ground that has no floor (the old way, on the landscape's heights, never through a
    // structure): it takes it through `old_way_stride`, which the dry run takes every such stride through as well (#46: a leg over a
    // node town's own landscape was answered clear for its whole length and the walker refused). The walker keeps neither the
    // landscape's heights nor the open-step test; the dry run's stride is the same function's.
    assert(has(walker_step, "aoc::world::old_way_stride(world_ground(), walker.walk, from_x, from_y, npc.z, standing,"));
    assert(has(walker_step, "out.stop = old_way.stop;"));
    assert(!has(walker_step, "open_step(") && !has(walker_step, "settled_height_cm(") && !has(walker_step, "terrain()"));
    const auto ground_check_source = read_source(root / "src/world/ambient_ground_check.cpp");
    const auto dry_run = between(ground_check_source, "AmbientGroundCheck::Walked AmbientGroundCheck::walk(", "\n}\n");
    assert(has(dry_run, "old_way_stride(*ground_, walk, x, y, feet, 0.0, agent)"));
    const auto leg_open = between(movement, "bool GameServer::ambient_leg_open(", "/// A leg: a walker of kind");
    assert(has(leg_open, "aoc::world::ground_stride(world_ground(), npc.x, npc.y, npc.z - standing, to_x, to_y, npc_agent(npc),"));
    assert(has(leg_open, "return !stride.stuck;"));
    assert(!has(leg_open, "step_creature(") && !has(leg_open, "step_got_nowhere("));
    assert(in_order(server, "respawn_at_home(*npc);", "ambient_creature_opened(*npc, pop->second.placement);"));

    // An unwatched player target cannot be chased: chase reports reachable=false, standing=true, held=false so both
    // fight_with_plan and the legacy chase tick npc_evade_ and leash via NavAbuse instead of holding bInCombat forever.
    const auto chase_outcome = between(movement_inl, "struct ChaseOutcome {", "};");
    assert(in_order(chase_outcome, "bool reachable = true;", "bool standing = false;"));
    assert(in_order(chase_outcome, "bool standing = false;", "bool held = false;"));
    const auto chase_fn = between(movement, "GameServer::ChaseOutcome GameServer::chase(", "\n}");
    assert(has(chase_fn, "if (!cs || !watching(*cs, npc)) return {false, true, false};"));
    assert(!has(chase_fn, "if (!cs || !watching(*cs, npc)) return {};"));
    assert(has(attacks, "read_options.nav_abuse = ai.leash.nav_abuse_leashes && ai.evade.enabled &&"));
    assert(has(attacks, "in_reach ? !movement_locked && nav_goal_off_mesh(*npc, *who).value_or(false) : !outcome.reachable;"));
    assert(has(attacks, "const auto cause = npc_evade_.tick(actor, target, no_way, in_reach,"));
    const auto plan_evade = between(attacks, "std::optional<bool> no_way = aoc::world::plan_no_way(", "if (!chosen) return;");
    assert(has(plan_evade, "outcome.reachable, at_goal, goal_off_mesh);"));
    assert(has(plan_evade, "const auto cause = npc_evade_.tick(actor, target, no_way, in_reach,"));

    // #2001: population-asset LeashRadius overrides route through resolve_spawn_leash_radius_cm with the configured floor
    // so short 2500 cm shaman overrides fall back to class LeashDistance instead of instantly resetting on bow pulls.
    const auto spawn_leash = between(attacks, "std::optional<double> GameServer::npc_spawn_leash_radius(", "\n}");
    assert(inside_one_function(spawn_leash));
    assert(has(spawn_leash, "aoc::world::resolve_spawn_leash_radius_cm("));
    assert(has(spawn_leash, "rule.spawn_override, rule.min_spawn_override_cm);"));

    std::cout << "npc reset pins: the death settles, the departure, the world the tick reads, the course switch and the arrival "
                 "stand where the components expect them\n";
    return 0;
}
