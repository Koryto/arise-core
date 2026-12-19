// Included INSIDE GameServer::gm_kill_creature (net/game_server/game_server_console.cpp) and inside the same-named member of
// the recording host of test_gm_dev_api_pins, which runs the dev API's `creature.kill` over it: one body, so the console's
// `creature.kill` and the chat command `!slay` are one death. Moved here out of gm_dev_api.inl's `creature.kill`, unchanged.
//
// A GM's kill of a creature by its actor, with no player behind it: nobody is credited, so no experience, loot, quest, event
// or node experience is paid, and no fake killer is picked. Returns what happened: `killed` false for an unknown or an
// already dead actor (nothing changed); `dead` false only for a wagon that stands after the kill (see below).
const auto* npc = npc_combat_.find(actor);
if (!npc || !npc_combat_.kill(actor)) return GmKill{};
npc_aggro_.forget(actor);
log_population_state(actor, "killed");
// A wagon's Health is CaravanService's (caravans.inl `wagon_struck`): the kill leaves its body at 0 and the service takes it from there -- the death tick, the crates after 0.96 s, the failure
// tick, the close -- exactly as after a blow that killed it. Without this the body is dead and the wagon stands, a wagon no blow can kill again ("dead"). A wagon has no creature death either
// (`queue_npc_death`): its watchers are told by the service, not by the sends below. True for a wagon alone.
const bool wagon = wagon_struck(actor);
// The answer for a wagon is the service's: one that took no blow (its turn-in's outcome is not known) stands, whatever its body in the combat world says, and the GM is told so.
const bool dead = !(wagon && wagon_stands(actor));
// kill() owns the world's death journal and respawn clock (world/npc_combat.h), which `tick_population_slots` drains to retire an attached character
// (the totem tree); notify every watcher through the normal health/death sends, including a GM spawn's owner, without picking a fake killer.
for (auto& [key, cs] : clients_) {
    if (wagon || !watching(cs, *npc)) continue;
    replicate_npc_health(cs, cs.addr, key, actor);
    cs.deaths_to_send.push_back(actor);
}
return GmKill{true, dead};
