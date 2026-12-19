// Included inside GameServer, after monster_population.inl, whose radius,
// cadence and channel pool this borrows. Runtime access holds client_mu_.
//
// The world objects that are not creatures. Here that is the Embersprings
// (the outposts' crafting stations ride the same tick, crafting_stations.inl):
// 64 attunable respawn shrines, placed once at startup from
// config/world/embersprings.json and opened to a connection that comes within
// the population's radius, closed again when it leaves -- the same rule, the
// same channels and the same sequence discipline as a monster, and none of a
// monster's state. The same tick asks whether the player has just discovered
// one of the shrines it has open (net/emberspring_service.h). A shrine is
// not in `population_actors_` or `npc_combat_`, so it has no health, cannot
// be targeted, fought, killed or rerolled, is not counted by !population or
// the panel, and !spawnmonster cannot name it: the catalog only holds
// NPCPawn Blueprints and this is an AActor (docs/embersprings.md).
aoc::world::EmberspringSet embersprings_;
// Parallel to `embersprings_.shrines`: the GUIDs and the wire inputs, minted
// once so every connection sees the same actor, as retail kept one GUID for
// the Kal Torhum shrine across five captures.
std::vector<aoc::net::EmberspringPlacement> emberspring_placements_;
// The population's own radius when it is loaded. Without it, world.json's
// value -- `visibility_radius_cm` 25000, the radius the world is played at --
// so --no-monster-population leaves the shrines where they would be.
static constexpr double kWorldObjectFallbackRadiusCm = 25000;
double world_object_radius_cm_ = kWorldObjectFallbackRadiusCm;
int world_object_opens_per_tick_ = 1, world_object_tick_ms_ = 500;
std::chrono::steady_clock::time_point world_object_next_tick_{};
bool world_objects_initialized_ = false;
// The points a corrupted player gets up at instead of an Emberspring
// (config/world/corruption-respawns.json, docs/embersprings.md, "A corrupted
// player's respawn"). Declared before `emberspring_`, which holds a pointer to
// it (`EmberspringService::set_corruption_respawns`) and so is destroyed first.
// Empty until `initialize_world_objects` has read the file; a file that cannot
// be read leaves it empty and the service without it.
aoc::world::CorruptionRespawnSet corruption_respawns_;
// The boxes a player's move may not enter (config/world/restricted-volumes.json, world/restricted_volumes.h,
// docs/restricted-volumes.md), read once at start by `load_restricted_volumes` and asked by `judge_movement`.
// Empty until read, and when the file cannot be: nobody is refused.
aoc::world::RestrictedVolumes restricted_volumes_;
void load_restricted_volumes();
bool initialize_world_objects();
void load_corruption_respawns();
void tick_world_objects();
