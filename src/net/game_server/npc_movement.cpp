// Out-of-line GameServer members split from npc_movement.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "abilities/npc_swing_motion_policy.h"
#include "config/dev_settings.h"
#include "features/live_rates/data/balance_settings.h"
#include "features/live_rates/data/live_rates.h"
#include "world/chase_separation.h"
#include "world/leash_return_policy.h"
#include "world/npc_lunge.h"
#include "world/npc_teleport.h"
#include "world/npc_turn.h"
#include "world/within_radius.h"

#include <cmath>
#include <limits>

namespace {

/// Whether a non-boss creature currently has a standing crowd-control effect
/// that disables rotation (such as Status_OffBalance, Status_Frozen, or Stun).
bool npc_rotation_locked(const aoc::world::NpcCombatant& npc,
                         std::chrono::steady_clock::time_point now,
                         const aoc::abilities::EffectRecordCatalog& effect_records,
                         const aoc::abilities::CrowdControlRecordCatalog& crowd_control_records) {
    return !aoc::world::ignores_crowd_control(npc.monster_definition)
        && aoc::world::locks_rotation(npc.status, now, effect_records, crowd_control_records);
}

}  // namespace

const aoc::world::CreatureAiTuning& GameServer::creature_ai() const { return creature_ai_; }


/// `AOC_CREATURE_AI_TUNING` (config/dev_settings.h), resolved beside the
/// runtime the way `AOC_PLOTS_TUNING` is, and said in one line.
void GameServer::load_creature_ai() {
    const std::filesystem::path configured = aoc::config::dev_settings::text("AOC_CREATURE_AI_TUNING");
    const auto path = aoc::util::resolve_runtime_directory(configured.parent_path()) / configured.filename();
    creature_ai_ = aoc::world::CreatureAiTuning::load(path);
    spdlog::info("[Movement] Creature AI ({}): {}", path.string(), creature_ai_.describe());
    // Guards (docs/creature-ai.md, "Guards"): the relationship lookup's
    // alignment context walk is theirs, and goes with them.
    catalogs_.set_relationship_context_walk(creature_ai_.guards.enabled && creature_ai_.guards.context_walk);
    spdlog::info("[Combat] Guards: {}", creature_ai_.describe_guards());
}


/// All of them forgotten: a death, a respawn, a despawn. A respawn, a reroll and a despawn are the three roads a
/// creature leaves the state a dialogue put it in (`respawn_at_home`, `reroll_population_actor`,
/// `retire_population_corpse`).
void GameServer::forget_creature_ai(uint64_t actor) {
    npc_evade_.forget(actor);
    npc_chase_cursors_.erase(actor);
    npc_footsteps_.erase(actor);
    npc_detection_.forget(actor);
    npc_adjusted_aggro_.forget(actor);
    npc_stood_up_at_.erase(actor);
    npc_regen_.forget(actor);
    forget_creature_sight(actor);
    npc_turns_.erase(actor);
    forget_creature_guards(actor);
    // The alignments a dialogue changed (creature_alignments.inl): a creature that stands up again is a new spawn.
    creature_alignments_.forget(actor);
    forget_creature_nav(actor);
    for (auto it = npc_chasers_.begin(); it != npc_chasers_.end();) {
        std::erase(it->second, actor);
        it = it->second.empty() ? npc_chasers_.erase(it) : std::next(it);
    }
}


/// A steady clock's time as seconds, the clock the player's trail keeps
/// (world/ground_trail.h).
double GameServer::steady_seconds(std::chrono::steady_clock::time_point at) {
    return std::chrono::duration<double>(at.time_since_epoch()).count();
}


/// The moves a packet carried, onto the player's grounded trail
/// (world/ground_trail.h): each in order, grounded in MOVE_Walking or
/// MOVE_NavWalking -- the packed mode read as a ridden mount's is
/// (`aoc::world::grounded_movement_mode`: UE's ground-mode bit 3 aside,
/// a custom mode never). A teleport under way (its moves answered with a
/// correction) or a ride cuts it instead -- the next grounded move starts
/// a new segment. Called from the receive path for an in-order packet
/// whose position is trusted (game_server_receive.inl).
void GameServer::feed_ground_trail(ClientState& cs, const std::vector<aoc::wire::PackedCharacterMove>& moves,
                       const aoc::net::EmberspringService::TeleportMoves& teleport, bool in_order) {
    if (!in_order) return;
    if (!teleport.corrections.empty() || (cs.active_mount && cs.active_mount->ridden)) {
        cs.ground_trail.cut();
        return;
    }
    const double now = steady_seconds(std::chrono::steady_clock::now());
    const auto rule = creature_ai().trail_rule();
    for (const auto& move : moves) {
        if (!aoc::net::valid_character_position(move.location)) continue;
        const bool grounded = aoc::world::grounded_movement_mode(move.movement_mode);
        cs.ground_trail.observe(move.location[0], move.location[1], move.location[2], grounded, now, rule);
    }
}


/// What a creature can tell of the floor under a player, and whether it
/// may notice them (`aoc::world::contender_ground`, world/contender_ground.h;
/// docs/creature-ai.md): the heights file's ground, their grounded trail,
/// and -- riding -- the ridden mount's own moves (`ActiveMount::footing`).
/// Nothing known of somebody whose position is not known.
aoc::world::ContenderGround GameServer::contender_floor(const ClientState& cs, std::chrono::steady_clock::time_point now) {
    if (!cs.position_current) return {};
    const auto& at = *cs.position_current;
    const double x = at[0], y = at[1], z = at[2];
    const auto* ridden = cs.active_mount && cs.active_mount->ridden ? &cs.active_mount->footing : nullptr;
    const auto landscape = !cs.char_id.empty()
        ? contender_floor_cache_.lookup(cs.char_id, x, y, [this](double lx, double ly) {
              return visible_landscape(lx, ly);
          })
        : visible_landscape(x, y);
    return aoc::world::contender_ground(x, y, z, landscape, cs.ground_trail, steady_seconds(now), ridden,
                                        creature_ai().ground_rule());
}


/// How much higher than its z says a creature's floor may really be:
/// one still standing where the population placed it, whose placement z
/// sits anywhere from the ground to its standing height over it
/// (docs/open-defects.md, "A GM goblin stands lower than the world's
/// own"), may be up to its standing height higher; one that has walked
/// stands at a floor plus its standing height, and none. Still standing
/// there is its placement's x and y as well as its z: an `Approach` or a
/// `Ride` holds its height wherever it goes. And none where the heights
/// file stands the placement on the ground plus its standing height
/// (`aoc::world::placement_floor_slack_cm`).
double GameServer::placement_slack_cm(const aoc::world::NpcCombatant& npc, double standing_cm) {
    const auto entry = population_actors_.find(npc.actor_guid);
    if (entry == population_actors_.end()) return 0.0;
    // Stood on its floor by the ground (`spawn_ground`): its floor is
    // known to the centimetre, and there is no slack to give it.
    if (const auto* ground = spawn_ground(entry->second.placement); ground && ground->known) return 0.0;
    const auto home = home_of(npc);
    if (!home) return 0.0;
    return aoc::world::placement_floor_slack_cm(home->x_cm, home->y_cm, home->z_cm, npc.x, npc.y, npc.z, standing_cm,
                                                terrain().ground(home->x_cm, home->y_cm));
}


/// A creature's own floor for its reach in three dimensions
/// (`NpcAggro::within_reach_3d`), or nothing for the flat reach
/// (`reach_3d` off).
std::optional<double> GameServer::npc_reach_floor(const aoc::world::NpcCombatant& npc) const {
    if (!creature_ai().reach_3d) return std::nullopt;
    return npc.z - aoc::world::standing_height_of(npc.monster_definition);
}


/// How much of the height between a creature and a player its reach does
/// not count, either way: a step's worth.
double GameServer::npc_reach_slack_cm(const aoc::world::NpcCombatant&) const {
    if (!creature_ai().reach_3d) return 0.0;
    return creature_ai().grounding.step_height_cm;
}


/// How much more it does not count for a player above it: its
/// placement's own slack while it still stands there
/// (`placement_slack_cm`) -- its real floor may be that much higher, never
/// lower -- and never so much that the two together pass
/// `blind_rise_max_cm`, the most any of its slack ever lifts it.
double GameServer::npc_reach_slack_up_cm(const aoc::world::NpcCombatant& npc) {
    if (!creature_ai().reach_3d) return 0.0;
    const auto& rule = creature_ai().grounding;
    const double room = std::max(0.0, rule.blind_rise_max_cm - std::max(0.0, rule.step_height_cm));
    return std::min(placement_slack_cm(npc, aoc::world::standing_height_of(npc.monster_definition)), room);
}


/// Full health, and every connection that has it open told so; false,
/// with nothing sent, for a corpse or one already whole. What the leash's
/// arrival, a walk home and a let-go creature each come to.
bool GameServer::restore_full_health(const aoc::world::NpcCombatant& npc) {
    if (!npc.alive() || npc.health >= npc.max_health) return false;
    if (!(npc_combat().restore(npc.actor_guid, static_cast<float>(npc.max_health)) > 0)) return false;
    for (auto& [client_key, cs] : clients_)
        if (watching(cs, npc)) replicate_npc_health(cs, cs.addr, client_key, npc.actor_guid);
    return true;
}


/// How fast a creature runs, for a chase and a walk home: its class's own
/// `MaxRunSpeed` (MonsterDefinition::run_speed_cm_s), else NPCPawn's. At
/// its whole share: a snare's and a `MoveSpeedMult` modifier's own shares
/// come off it step by step (`tick_npc_movement`, `world::movement_scale`,
/// `aoc::world::move_speed_mult_scale`). Times the operator's move_creature (features/live_rates; 1 unless set).
double GameServer::run_speed(const aoc::world::NpcCombatant& npc) {
    // `!mob ... stationary`: it fights where it stands, the totem's way.
    if (npc.behaviour == aoc::world::MobBehaviour::Stationary) return 0.0;
    const auto& definition = npc.monster_definition;
    return (definition && definition->run_speed_cm_s ? *definition->run_speed_cm_s : kChaseSpeedCmS) *
           aoc::live_rates::factor(aoc::live_rates::Rate::MoveCreature);
}


/// The creature's own `MoveSpeedMult` before any status effect touches
/// it: the design's own chain (`NpcStatCatalog::stat`, world/npc_stats.h),
/// the same lookup a swing's own power reads (`npc_damage`,
/// net/game_server/npc_attacks.inl) -- see world/move_speed_mult.h's own
/// file comment for why this is 1.05 for an ordinary creature, not 1.
/// `NpcStatCatalog::stat` returns 0 for an archetype the distributions do
/// not carry (`max_health`'s own doc, world/npc_stats.h), which is not a
/// real `MoveSpeedMult` any creature has; 1 stands in, same as before
/// this read the design at all.
/// The fields it reads (archetype, level, elite rank, class definition) are
/// `MoveSpeedMemo`'s key (world/move_speed_memo.h): an input added here
/// belongs in that key too.
float GameServer::move_speed_mult_base(const aoc::world::NpcCombatant& npc) {
    ensure_stat_design();
    if (!stat_design_) return 1.0f;
    const auto value = npc_stats().stat(*stat_design_, npc.archetype, static_cast<uint32_t>(npc.level),
                                        kMoveSpeedStat, npc.elite_rank,
                                        npc.monster_definition ? &npc.monster_definition->weights : nullptr,
                                        aoc::world::stat_scaling_for(npc.monster_definition));
    return std::isfinite(value) && value > 0 ? value : 1.0f;
}


/// `MoveSpeedMult`'s own `value_min`/`value_max`
/// (design/stat-definitions.json:27142, :27144), read the way
/// `DamageMath::target_mitigation` reads Mitigation's -- `stats::
/// literal_bound`, since both are plain numbers, not expressions. Not a
/// verified retail clamp on this stat (world/move_speed_mult.h's own file
/// comment). Neither, without stat design loaded.
std::pair<std::optional<float>, std::optional<float>> GameServer::move_speed_mult_bounds() {
    ensure_stat_design();
    return npc_walk_speed_.bounds(stat_design_.get());
}


/// The main landscape's heights (world/terrain_heights.h), read once from
/// `terrain/verra-heights.bin` beside the runtime, which `tools/pak
/// --terrain` writes out of the game's own files. With them, `!nudge` and
/// `!walk` move a creature along the ground, keeping the height above it
/// it started with; a chase and the walk home close on the floor their
/// goal stands on instead, in step with the ground they cover
/// (`settle_height`, `aoc::world::settled_height_cm`,
/// world/standing_height.h). Without them, off the landscape, or on a
/// floor well over it or under it (a town's, a dungeon's --
/// `aoc::world::on_landscape`), every one of them keeps its height, or a
/// sloping walk closes on the height it was aimed at without knowing the
/// ground between here and there, as before.
const aoc::world::TerrainHeights& GameServer::terrain() {
    if (terrain_loaded_) return terrain_;
    terrain_loaded_ = true;
    const auto path = aoc::util::resolve_runtime_directory("terrain") / "verra-heights.bin";
    terrain_ = aoc::world::TerrainHeights::load(path);
    if (!terrain_.empty())
        spdlog::info("[Movement] Terrain heights: {} landscape components from {}", terrain_.size(), path.string());
    else if (!terrain_.problem().empty())
        spdlog::warn("[Movement] {} was not read: {}", path.string(), terrain_.problem());
    else
        spdlog::info("[Movement] No terrain heights at {}: a moved creature keeps its height", path.string());
    return terrain_;
}


/// Where Verra_World_Master cuts visibility holes in its main landscape (cave mouths, carved town bowls):
/// `terrain/verra-holes.bin` (`tools/pak --terrain-holes`), unpacked beside `verra-heights.bin` by `aoc_terrain`.
/// Missing: empty, so WorldGround treats the main landscape as uncut as before.
const aoc::world::TerrainHoles& GameServer::terrain_holes() {
    if (terrain_holes_loaded_) return terrain_holes_;
    terrain_holes_loaded_ = true;
    const auto path = aoc::util::resolve_runtime_directory("terrain") / "verra-holes.bin";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        spdlog::info("[Movement] No terrain holes at {} (cave mouths keep the main landscape slab)", path.string());
        return terrain_holes_;
    }
    terrain_holes_ = aoc::world::TerrainHoles::load(path);
    if (!terrain_holes_.empty())
        spdlog::info("[Movement] Terrain holes: {} holed landscape components from {}", terrain_holes_.components(),
                     path.string());
    else if (!terrain_holes_.problem().empty())
        spdlog::warn("[Movement] {} was not read: {}", path.string(), terrain_holes_.problem());
    return terrain_holes_;
}


/// Secondary (non-main) LandscapeStreamingProxy floors (e.g. Ursine Caves' 63-quad landscape, #916/#938):
/// `terrain/verra-secondary-landscapes.bin` (`tools/pak --secondary-landscapes`), unpacked beside `verra-heights.bin`.
const aoc::world::SecondaryLandscapes& GameServer::secondary_landscapes() {
    if (secondary_landscapes_loaded_) return secondary_landscapes_;
    secondary_landscapes_loaded_ = true;
    const auto path = aoc::util::resolve_runtime_directory("terrain") / "verra-secondary-landscapes.bin";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        spdlog::info("[Movement] No secondary landscapes at {}", path.string());
        return secondary_landscapes_;
    }
    secondary_landscapes_ = aoc::world::SecondaryLandscapes::load(path);
    if (!secondary_landscapes_.empty())
        spdlog::info("[Movement] Secondary landscapes: {} components from {}", secondary_landscapes_.components(),
                     path.string());
    else if (!secondary_landscapes_.problem().empty())
        spdlog::warn("[Movement] {} was not read: {}", path.string(), secondary_landscapes_.problem());
    return secondary_landscapes_;
}


/// Every placed piece of collision on Verra that blocks a pawn -- rocks,
/// cliffs, ruins, walls, bridges, floors (world/structure_collision.h) --
/// from `collision/verra-collision.bin` beside the runtime, which the
/// aoc_collision target unpacks out of Git LFS (docs/structure-collision.md).
/// The header and tables are read the first time this is asked, a tile's
/// placements and a mesh's triangles the first time a query reaches them.
/// Missing, or `collision.enabled` off, it is empty: the landscape alone,
/// as before.
const aoc::world::StructureCollision& GameServer::structures() {
    if (structures_loaded_) return structures_;
    structures_loaded_ = true;
    if (!creature_ai().collision.enabled) {
        spdlog::info("[Movement] Structure collision off (collision.enabled): creatures walk the landscape alone");
        return structures_;
    }
    const auto path = aoc::util::resolve_runtime_directory("collision") / "verra-collision.bin";
    structures_ = aoc::world::StructureCollision::load(path);
    if (!structures_.empty())
        spdlog::info("[Movement] Structure collision: {} meshes in {} tiles from {}; creatures stand on its "
                     "floors and walk round its solids", structures_.mesh_count(), structures_.tile_count(),
                     path.string());
    else if (!structures_.problem().empty())
        spdlog::warn("[Movement] {} was not read: {}; creatures walk the landscape alone", path.string(),
                     structures_.problem());
    else
        spdlog::warn("[Movement] No structure collision at {}: creatures walk the landscape alone (build "
                     "aoc_collision with git-lfs)", path.string());
    return structures_;
}



/// Every couple of seconds, from the combat pass: where the players are now, for the warmer to read round. Under
/// client_mu_. Off with the collision, or with AOC_GROUND_WARMER_OFF=1.
void GameServer::warm_ground_near_players(std::chrono::steady_clock::time_point now) {
    if (now - ground_warmed_at_ < std::chrono::seconds(2)) return;
    ground_warmed_at_ = now;
    if (!creature_ai().collision.enabled || aoc::config::dev_settings::flag("AOC_GROUND_WARMER_OFF")) return;
    const auto& store = structures();
    if (store.empty()) return;
    if (!ground_warmer_) {
        ground_warmer_ = std::make_unique<aoc::world::GroundWarmer>(store);
        spdlog::info("[Movement] Ground warmer: reading the collision {:.0f} m round each player ahead of its creatures",
                     aoc::world::GroundWarmer::kRadiusCm / 100.0);
    }
    std::vector<std::array<double, 2>> places;
    for (const auto& [key, cs] : clients_)
        if (!cs.bot && cs.position_current)
            places.push_back({static_cast<double>((*cs.position_current)[0]), static_cast<double>((*cs.position_current)[1])});
    ground_warmer_->want(std::move(places));
}


/// The ground a creature stands on: the landscape (`terrain`) and the
/// structures on it (`structures`) together (world/world_ground.h), made
/// once. With `collision.navmesh_only` only the rocks retail's own
/// navmesh sees count.
const aoc::world::WorldGround& GameServer::world_ground() {
    if (!world_ground_) {
        aoc::world::GroundOptions options;
        if (creature_ai().collision.navmesh_only)
            options.filter = {aoc::world::StructureCollision::kNavRelevant,
                              aoc::world::StructureCollision::kNullArea};
        world_ground_.emplace(make_ground(options));
    }
    return *world_ground_;
}

aoc::world::WorldGround GameServer::make_ground(const aoc::world::GroundOptions& options) {
    const auto& solids = structures();
    aoc::world::WorldGround ground(&terrain(), solids.empty() ? nullptr : &solids, options);
    const auto& holes = terrain_holes();
    if (!holes.empty()) ground.use_holes(&holes);
    const auto& sl = secondary_landscapes();
    if (!sl.empty()) ground.use_secondary_landscapes(&sl);
    // The node towns' own ground (terrain/node-platform-heights.bin): a creature in a town stands and walks on
    // it, not on the main landscape some 45 m under it — or 114 m over it in a carved hillside bowl (`#930`,
    // `WorldGround::use_town_surface`).
    ground.use_town_surface([this](double x, double y) { return node_platforms().surface(x, y); });
    return ground;
}


/// The landscape a body at (x, y) stands on: the world's ground's (`WorldGround::landscape_z`), which inside a node
/// town is the town's own where it is the higher, with `collision.enabled`; else the main landscape's heights.
std::optional<double> GameServer::visible_landscape(double x, double y) {
    return creature_ai().collision.enabled ? world_ground().landscape_z(x, y) : terrain().ground(x, y);
}


/// The agent a creature walks the ground as: the navmesh agent it walks (world/creature_ground.h `walking_agent`).
aoc::world::GroundAgent GameServer::npc_agent(const aoc::world::NpcCombatant& npc) {
    return aoc::world::walking_agent(npc.body_radius_cm, nav_agent_of(npc) == aoc::world::NavMesh::Agent::Large);
}


/// The node towns that stand on a landscape of their own, which neither
/// the heights file nor the collision has (`aoc::world::NodePlatforms`,
/// world/creature_ground.h): every typed node of the map in
/// design/city-nodes.json, its platform's footprint at its location and
/// yaw from config/world/node-platforms.json, read once. On one's own
/// landscape (`NodePlatforms::keeps`) a floor far down is the main
/// landscape under the town, not a creature's floor. Without the file, the
/// 750 m boxes as before (said in a warning).
const aoc::world::NodePlatforms& GameServer::node_platforms() {
    if (!node_platforms_) {
        const auto path = aoc::util::resolve_runtime_directory("config/world") / "node-platforms.json";
        std::string problem;
        node_platforms_.emplace(aoc::world::load_node_platforms(city_node_catalog(), path, problem));
        if (node_platforms_->footprints() == 0)
            spdlog::warn("[Movement] {} was not read ({}): {} node towns stand on a landscape of their own within "
                         "750 m of their location, and a creature there keeps a placement whose floor is far up or "
                         "down", path.string(), problem, node_platforms_->size());
        else
            spdlog::info("[Movement] {} node towns stand on a landscape of their own (their typed nodes): {} by "
                         "their platform's footprint in {}, {} by the 750 m box (no platform for their layout); a "
                         "creature on it keeps a placement whose floor is far up or down",
                         node_platforms_->size(), node_platforms_->footprints(), path.string(),
                         node_platforms_->size() - node_platforms_->footprints());
        // The towns' own heights, which the water a cast finds asks (world/water_ground.h).
        const auto heights_path = aoc::util::resolve_runtime_directory("terrain") / "node-platform-heights.bin";
        auto heights = aoc::world::PlatformHeights::load(heights_path);
        if (heights.empty())
            spdlog::warn("[Movement] No node towns' heights at {}{}{}: water inside a node town answers by each 63 m "
                         "component's highest point, so a town's river is dry (docs/fishing.md \"Where you can fish\")",
                         heights_path.string(), heights.problem().empty() ? "" : ": ", heights.problem());
        else
            spdlog::info("[Movement] Node towns' heights: {} towns on {} levels from {}", heights.nodes(),
                         heights.levels(), heights_path.string());
        node_platforms_->use_heights(std::move(heights));
    }
    return *node_platforms_;
}


/// Where a population placement stands its creature on the ground the
/// landscape and the structures make (`aoc::world::place_spawn`): worked
/// out once per placement -- the point does not move -- the first time it
/// is asked (its first open, its home, its respawn, the first time the
/// AI looks at it), and kept. Null with `collision.enabled` off. Its
/// `known` false is a point whose floor neither file has (a node town's
/// own landscape, a cave's floor under one far up): kept where the
/// population file stands it, and walked on the landscape's heights
/// (`ground_walker_step`). Feet inside a solid, or buried in the ground,
/// always come out; feet over a floor far down drop onto it, but on a node town's own landscape (`node_platforms`);
/// one the platform table stood on it (`NpcPlacement::platform_ground`) is kept as it stands, on no floor of theirs.
const aoc::world::SpawnGround* GameServer::spawn_ground(const aoc::world::NpcPlacement& placement) {
    if (!creature_ai().collision.enabled) return nullptr;
    if (const auto it = spawn_ground_.find(placement.id); it != spawn_ground_.end()) return &it->second;
    const auto placed = place_population_spawn(placement);
    ++spawn_ground_counts_[static_cast<size_t>(placed.why)];
    if (placed.why == aoc::world::SpawnGround::Why::Moved && (placed.moved_cm > 50.0 || std::abs(placed.dz_cm) > 50.0))
        spdlog::info("[Population] {} ({}) stands {:.0f} cm across and {:+.0f} cm off its placement: {}{}{}",
                     placement.id, placement.archetype, placed.moved_cm, placed.dz_cm,
                     aoc::world::describe(placed.why),
                     placed.was_inside ? ", out of the solid it was in"
                         : placed.buried ? ", up out of the ground it was buried in" : "",
                     placed.far_out ? " (past the nearest 10 m: the open ground beside it, or the top)" : "");
    else if (placed.why == aoc::world::SpawnGround::Why::FarDown || placed.why == aoc::world::SpawnGround::Why::FarUp)
        spdlog::debug("[Population] {} ({}) keeps its placement: {} ({:+.0f} cm)", placement.id,
                      placement.archetype, aoc::world::describe(placed.why), placed.dz_cm);
    return &spawn_ground_.emplace(placement.id, placed).first->second;
}


aoc::world::SpawnGround GameServer::place_population_spawn(const aoc::world::NpcPlacement& placement) {
    const double standing = aoc::world::standing_height_of(placement.monster_definition);
    const double radius = placement.monster_definition ? placement.monster_definition->body_radius_cm
                                                       : aoc::world::kDefaultNpcBodyRadiusCm;
    return placement.platform_ground ? aoc::world::platform_ground_spawn(placement) : aoc::world::place_spawn(
        world_ground(), placement.x_cm, placement.y_cm, placement.z_cm, standing, aoc::world::creature_agent(radius),
        creature_ai().collision.spawn_search_cm,
        node_platforms().keeps(world_ground(), placement.x_cm, placement.y_cm, placement.z_cm - standing) &&
            !onto_town_ground(placement));
}



/// Where a player sent to the point (x, y, z) by a GM stands: on the floor nearest that z, as a spawn point stands a
/// creature (`aoc::world::place_spawn`, the landscape, a node town's own ground, the structures, a cave's floor), with
/// a player's capsule. A point under the ground comes up onto it; one inside a rock comes out beside it; one in the sky
/// drops onto what is under it. "Some teleports throw you under the ground, like the location-based traveller" (reported
/// 2026-11-10): the GM console's map and saved places and `!goto x y z` gave a z the player was held at and dropped from,
/// and a z under the terrain dropped them further in. With no floor of the two files there, the landscape's own height
/// when the point is under it, else the point as given.
std::array<double, 3> GameServer::player_landing(double x, double y, double z) {
    constexpr double kStanding = aoc::world::kPlayerStandingHeightCm;
    constexpr double kAbove = aoc::world::ActionTeleport::kArrivalAboveCm;
    const auto nav_floor = nav_mesh().empty() ? std::nullopt : nav_mesh().floor(x, y, z - kStanding);
    if (creature_ai().collision.enabled) {
        const bool platform = !node_platforms().landscape(x, y).has_value() && node_platforms().within(x, y);
        const auto landed = aoc::world::land_player_point(world_ground(), x, y, z, kAbove,
                                                          creature_ai().collision.spawn_search_cm, platform, nav_floor);
        if (landed.grounded) {
            if (std::abs((landed.floor_z + kStanding) - z) > 50.0 || landed.placed.moved_cm > 50.0 || landed.on_navmesh)
                spdlog::info("[Teleport] ({:.0f}, {:.0f}, {:.0f}) lands at ({:.0f}, {:.0f}, {:.0f}): {}", x, y, z,
                             landed.at[0], landed.at[1], landed.at[2],
                             landed.on_navmesh ? "on the navmesh floor" : aoc::world::describe(landed.placed.why));
            return landed.at;
        }
    }
    if (nav_floor && std::abs(*nav_floor - (z - kStanding)) <= aoc::world::kStuckFallCm)
        return {x, y, *nav_floor + kAbove};
    if (const auto ground = node_platforms().landscape(x, y)) {
        if (z - kStanding < *ground - 50.0) return {x, y, *ground + kAbove};
    } else if (const auto ground = terrain().ground(x, y); ground && z - kStanding < *ground - 50.0) {
        return {x, y, *ground + kAbove};
    }
    return {x, y, z};
}


/// Whether a node town's spawn is placed on the floor under it like any other, the town's own ground among them
/// (`WorldGround::use_town_ground`), rather than kept at its height (`NodePlatforms::keeps`): its wildlife and bandits
/// (`aoc::world::town_wildlife`) where its spawn snaps to the ground (`population_lowers`) and the town's ground is
/// known under it. Kept, one 8 m over the ground stood there and walked there: the client puts it on the ground while
/// it stands, so it popped up into the air whenever it moved (Hecribba's raptors and plants, the pirates of Wildport,
/// Arisalon and Tangled Post).
bool GameServer::onto_town_ground(const aoc::world::NpcPlacement& placement) {
    return placement.monster_definition && aoc::world::town_wildlife(placement.monster_definition->class_path) &&
           population_lowers(placement) && node_platforms().landscape(placement.x_cm, placement.y_cm).has_value();
}


/// A population creature no connection has opened yet still stands where
/// the load put it -- its placement, uncorrected (`add`,
/// world/npc_combat.h) -- until its first open grounds it (`home_of`,
/// monster_population.inl). The notice scan and the fight reach it before
/// that in a crowded place: opens go 8 a pass in actor order over the
/// whole 250 m, so one 15 m from a player can wait seconds. Here they
/// ground it the same way first, so its senses, its reach, the leash point
/// its fight records and every walk start from where it stands -- out of
/// the rock its placement may be in. Nothing for one that has moved since
/// (the open's own test), or for anything but a population creature.
void GameServer::ground_unopened(aoc::world::NpcCombatant& npc) {
    if (attached_characters_.is_planted_tree(npc.actor_guid)) return;
    const auto entry = population_actors_.find(npc.actor_guid);
    if (entry == population_actors_.end()) return;
    if (npc.x != entry->second.placement.x_cm || npc.y != entry->second.placement.y_cm) return;
    if (const auto home = home_of(npc)) {
        npc.x = home->x_cm;
        npc.y = home->y_cm;
        npc.z = home->z_cm;
        npc_combat_.moved(npc.actor_guid);
    }
}


/// Whether a creature walks on a node town's own landscape, which neither
/// file has: a population creature whose spawn was kept for one
/// (`SpawnGround::platform`), anything else inside a platform town's
/// footprint (`node_platforms`). Such a creature is never put on a floor of the two
/// files first (`aoc::world::step_creature`): that floor would be the
/// main landscape under its town.
bool GameServer::on_node_platform(const aoc::world::NpcCombatant& npc) {
    if (const auto entry = population_actors_.find(npc.actor_guid); entry != population_actors_.end()) {
        const auto* ground = spawn_ground(entry->second.placement);
        return ground && ground->platform;
    }
    return node_platforms().within(npc.x, npc.y);
}


/// Whether a population creature's placement was stood by a table on a floor
/// neither file has, and is kept there (`NpcPlacement::platform_ground`: a
/// node town's own landscape, design/population-platform-ground.json; a
/// cave's own floor, design/population-cave-ground.json): its `spawn_ground`
/// is `platform_ground_spawn`'s. Where a pull or a given-up walk sets it down
/// is kept as asked too, never put on a floor of the two files
/// (`aoc::world::set_down_spawn`): that floor would be the landscape over
/// the cave, the hole's floor under the town.
bool GameServer::platform_kept(const aoc::world::NpcCombatant& npc) const {
    const auto entry = population_actors_.find(npc.actor_guid);
    return entry != population_actors_.end() && entry->second.placement.platform_ground;
}


/// The structure collision is read a tile at a time, the first time a
/// query reaches one: a tile and its meshes take tens to a couple of
/// hundred milliseconds the first time (bench_creature_ai). Where every
/// player first stands -- each starting area's first start -- that is
/// done at start instead of on the combat thread when the first player
/// logs in: every spawn point within the open radius of it is placed on
/// its floor (`spawn_ground`), which reads what its first opens and fights
/// there will ask. Said in one line, with what the placing found so far.
void GameServer::warm_ground_near_starts() {
    if (!creature_ai().collision.enabled || population_actors_.empty() || structures().empty()) return;
    const auto began = std::chrono::steady_clock::now();
    size_t placed = 0, areas = 0;
    for (const auto& zone : starting_zones().zones()) {
        if (zone.starts.empty()) continue;
        ++areas;
        const auto& start = zone.starts.front();
        const std::array<double, 3> at{start.x, start.y, start.z};
        for (const auto& [actor, entry] : population_actors_)
            if (aoc::world::within_radius(entry.placement, at, population_radius_cm_)) {
                (void)spawn_ground(entry.placement);
                ++placed;
            }
    }
    using Why = aoc::world::SpawnGround::Why;
    const auto count = [&](Why why) { return spawn_ground_counts_[static_cast<size_t>(why)]; };
    spdlog::info("[Movement] Ground ready round {} starting areas: {} spawn points placed in {:.0f} ms ({} on "
                 "their floor, {} moved onto the nearest, {} kept where neither file has their floor); {} "
                 "collision tiles read", areas, placed,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count(),
                 count(Why::OnFloor), count(Why::Moved),
                 count(Why::NoData) + count(Why::NoFloor) + count(Why::FarDown) + count(Why::FarUp),
                 structures().stats().tiles_loaded);
}


/// Where a step leaves a creature's height (`aoc::world::settled_height_cm`,
/// world/standing_height.h): a sloping walk (a chase or a walk home)
/// closes on the goal's own height above the ground as it covers the
/// room left before its stop-short point, so it arrives at the goal's
/// height exactly when it stops short of it; one that does not slope
/// keeps whatever height above the ground it had, as before. A creature
/// that does not stand on the landscape -- on a town's floor over it --
/// takes none of the landscape's rise, by its own standing height
/// (`aoc::world::on_landscape`). Keeps `walk`'s own height in step, so a
/// later step off the landscape does not undo it.
void GameServer::settle_height(aoc::world::NpcCombatant& npc, aoc::world::NpcWalk& walk, double from_x, double from_y) {
    npc.z = aoc::world::settled_height_cm(npc.z, walk, terrain(), from_x, from_y,
                                          aoc::world::standing_height_of(npc.monster_definition));
    walk.z = npc.z;
}


/// Where a GM spawn of `definition` should stand in z: the landscape's
/// own ground at the spawn point plus the spawned class's own standing
/// height, where the GM is themselves standing on the landscape closely
/// enough to trust it there (`aoc::world::gm_spawn_height_cm`,
/// world/standing_height.h) -- never the GM's own z in that case, which
/// a jump, a mount or a crouch can put anywhere (docs/open-defects.md,
/// "A GM goblin stands lower than the world's own"). `definition` is
/// null for a `!spawn` captured template whose archetype the catalog
/// does not resolve either; it stands at a player's own, 98 cm.
///
/// With `collision.enabled`, the floor the landscape and the structures
/// make at the spawn point that the GM's own feet settle onto there
/// (`WorldGround::settle`, docs/structure-collision.md "Wired in"): a
/// rock's top, a ruin's floor, the landscape down a slope -- never inside
/// a rock. Where neither file has a floor within reach, as before.
double GameServer::gm_spawn_height_cm(const std::shared_ptr<const aoc::world::MonsterDefinition>& definition,
                          double x_cm, double y_cm, const std::array<double, 3>& from) {
    const double standing = aoc::world::standing_height_of(definition);
    if (creature_ai().collision.enabled) {
        const double radius = definition ? definition->body_radius_cm : aoc::world::kDefaultNpcBodyRadiusCm;
        if (const auto floor = world_ground().settle(x_cm, y_cm, from[2] - aoc::world::kPlayerStandingHeightCm,
                                                     aoc::world::creature_agent(radius)))
            return floor->z + standing;
    }
    return aoc::world::gm_spawn_height_cm(from[2], terrain().ground(from[0], from[1]),
                                          terrain().ground(x_cm, y_cm), standing);
}


/// Where a GM's authored placement (`!event`, `!boss`) stands its
/// creature: as a population placement does (`aoc::world::place_spawn`,
/// `collision.enabled`), else the population's rest-height rule as before.
/// `own_body` (a world event's creature): room over its feet for its own
/// capsule's height, not only the navmesh agent's 144 cm
/// (`aoc::world::creature_body_agent`), so a tall one under an arch comes out
/// beside it; where that finds no floor, the agent's answer.
std::array<double, 3> GameServer::gm_authored_spot(const std::shared_ptr<const aoc::world::MonsterDefinition>& definition,
                                       double x_cm, double y_cm, double z_cm, bool own_body) {
    const double standing = aoc::world::standing_height_of(definition);
    if (creature_ai().collision.enabled) {
        const double radius = definition ? definition->body_radius_cm : aoc::world::kDefaultNpcBodyRadiusCm;
        const bool keeps = node_platforms().keeps(world_ground(), x_cm, y_cm, z_cm - standing);
        if (own_body) {
            const auto placed = aoc::world::place_spawn(world_ground(), x_cm, y_cm, z_cm, standing,
                                                        aoc::world::creature_body_agent(radius, standing),
                                                        creature_ai().collision.spawn_search_cm, keeps);
            if (placed.known) return {placed.x, placed.y, placed.z};
        }
        const auto placed = aoc::world::place_spawn(world_ground(), x_cm, y_cm, z_cm, standing,
                                                    aoc::world::creature_agent(radius),
                                                    creature_ai().collision.spawn_search_cm, keeps);
        if (placed.known) return {placed.x, placed.y, placed.z};
    }
    return {x_cm, y_cm, aoc::world::population_rest_height_cm(z_cm, terrain().ground(x_cm, y_cm), standing, false)};
}

aoc::world::SpawnGround GameServer::mount_spawn_spot(double x_cm, double y_cm, double rider_x_cm, double rider_y_cm,
                                         double rider_z_cm, bool rider_grounded) {
    if (creature_ai().collision.enabled)
        return aoc::world::mount_summon_spot(
            world_ground(), x_cm, y_cm, rider_x_cm, rider_y_cm, rider_z_cm, rider_grounded,
            aoc::world::kDefaultNpcBodyRadiusCm, creature_ai().collision.spawn_search_cm,
            node_platforms().keeps(world_ground(), x_cm, y_cm, rider_z_cm - aoc::world::kPlayerStandingHeightCm));
    aoc::world::SpawnGround out;
    out.x = x_cm;
    out.y = y_cm;
    out.z = rider_z_cm;
    return out;
}


/// A dismissed mount's height after a step of its run-off from (from x, y),
/// where it stood at `z_cm`, to (x, y): along the world's ground, its height
/// over the floor kept (`aoc::world::mount_run_off_z`, Round 18 bug 12). With
/// `collision.enabled` off, or on a node town's platform, whose landscape the
/// two files do not hold: `z_cm`, as before.
double GameServer::mount_run_off_z(double from_x_cm, double from_y_cm, double x_cm, double y_cm, double z_cm) {
    if (!creature_ai().collision.enabled ||
        node_platforms().keeps(world_ground(), from_x_cm, from_y_cm, z_cm - aoc::world::kPlayerStandingHeightCm))
        return z_cm;
    return aoc::world::mount_run_off_z(world_ground(), from_x_cm, from_y_cm, x_cm, y_cm, z_cm,
                                       aoc::world::kDefaultNpcBodyRadiusCm);
}


/// Where a player arriving at `shrine` -- a respawn there, `!goto` -- is
/// put: `EmberspringSet::arrival`'s (x, y), held 3 to 5 m over the floor a
/// player stands on there -- retail's 3 m over the shrine's z is kept where
/// it already is (almost every shrine), and raised where it was under a
/// quay's or a terrace's floor or inside the landscape or a rock, wherever
/// the ground 2 m in front of a shrine is not the shrine's own height
/// (`aoc::world::grounded_arrival`, world/emberspring_ground.h;
/// docs/embersprings.md, "Arriving on the ground"). With
/// `collision.enabled` off, or nothing known there, the raw arrival.
std::array<double, 3> GameServer::emberspring_arrival(const aoc::world::Emberspring& shrine) {
    const auto raw = aoc::world::EmberspringSet::arrival(shrine);
    const auto a = grounded_respawn_arrival(raw, shrine.z_cm);
    if (a.grounded && std::abs(a.dz_cm) >= 1.0)
        spdlog::info("[Emberspring] {}: arrival grounded at ({:.0f}, {:.0f}, {:.0f}), {:+.0f} cm on the shrine's "
                     "own ({})", shrine.name, a.at[0], a.at[1], a.at[2], a.dz_cm,
                     aoc::world::describe(a.placed.why));
    return a.at;
}


/// Where a GM city/node teleport (`player.teleport` with `node`) lands: its settlement/harbour/outpost Emberspring
/// when one stands there, its harbour pier deck when it is a shrineless harbour, or refused for a zone with no point.
std::optional<aoc::world::NodeTeleportArrival> GameServer::node_teleport_arrival(const aoc::world::CityNodeRecord& node) {
    const bool grounded = creature_ai().collision.enabled;
    return aoc::world::node_teleport_arrival(node, goto_shrines(), grounded ? &world_ground() : nullptr,
                                             grounded ? &node_platforms() : nullptr,
                                             creature_ai().collision.spawn_search_cm);
}


/// The same for a corruption respawn (`IEmberspringSink::ground_arrival`,
/// docs/embersprings.md, "A corrupted player's respawn"): `raw`, the point
/// `kArrivalAboveCm` up, on the ground under it, with the point's own z
/// `anchor_z` where an Emberspring has its own.
std::array<double, 3> GameServer::corruption_respawn_arrival(const std::array<double, 3>& raw, double anchor_z) {
    const auto a = grounded_respawn_arrival(raw, anchor_z);
    if (a.grounded && std::abs(a.dz_cm) >= 1.0)
        spdlog::info("[Respawn] The corruption respawn at ({:.0f}, {:.0f}, {:.0f}): arrival grounded at ({:.0f}, "
                     "{:.0f}, {:.0f}), {:+.0f} cm on the point's own ({})", raw[0], raw[1], anchor_z, a.at[0],
                     a.at[1], a.at[2], a.dz_cm, aoc::world::describe(a.placed.why));
    return a.at;
}


std::optional<aoc::world::CorruptionRespawnPoint> GameServer::pick_corrupted_wilderness_respawn(
    const std::array<double, 3>& body, const std::function<uint32_t()>& roll) {
    if (!aoc::balance::corruption_wilderness_respawn_enabled()) return std::nullopt;
    aoc::world::WildernessRespawnConfig cfg;
    cfg.min_distance_cm = aoc::balance::corruption_wilderness_respawn_min_distance_m() * 100.0;
    cfg.max_distance_cm = aoc::balance::corruption_wilderness_respawn_max_distance_m() * 100.0;
    cfg.min_town_distance_cm = aoc::balance::corruption_wilderness_respawn_min_town_distance_m() * 100.0;
    cfg.min_emberspring_distance_cm = aoc::balance::corruption_wilderness_respawn_min_emberspring_distance_m() * 100.0;
    cfg.min_clearance_floor_cm = aoc::balance::corruption_wilderness_respawn_min_clearance_floor_m() * 100.0;
    cfg.max_attempts = aoc::balance::corruption_wilderness_respawn_max_attempts();
    cfg.arrival_above_cm = aoc::world::EmberspringSet::kArrivalAboveCm;
    cfg.spawn_search_cm = creature_ai().collision.spawn_search_cm;
    cfg.world_bound_cm = aoc::world::kWorldBoundCm;

    std::vector<aoc::world::WildernessRespawnExclusionDisc> towns;
    try {
        const auto& city_catalog = catalogs_.city_nodes(config_.design_directory);
        for (const int64_t guid : city_catalog.keys_on_map("Verra_World_Master")) {
            const auto* rec = city_catalog.record(guid);
            if (!rec) continue;
            if (rec->location[0] == 0.0 && rec->location[1] == 0.0) continue;
            towns.push_back({rec->location[0], rec->location[1], rec->radius});
        }
    } catch (const std::exception& error) {
        spdlog::warn("[Respawn] City nodes could not be read for corrupted wilderness exclusion: {}", error.what());
    }

    std::vector<aoc::world::WildernessRespawnExclusionDisc> shrines;
    const auto& all_shrines = emberspring_.goto_shrines().shrines;
    shrines.reserve(all_shrines.size());
    for (const auto& shrine : all_shrines) shrines.push_back({shrine.x_cm, shrine.y_cm, 0.0});

    const auto* water = water_volumes();
    const aoc::world::WildernessWaterCheck is_in_water = [water](double x, double y, double floor_z) -> bool {
        if (!water || water->empty()) return false;
        const aoc::world::WaterGroundAt ground_at = [floor_z](double, double) {
            return std::optional<double>(floor_z);
        };
        constexpr double kInf = std::numeric_limits<double>::infinity();
        return water->surface_at(x, y, floor_z, {0.0, kInf}, &ground_at).has_value();
    };

    const bool grounded = creature_ai().collision.enabled;
    const auto& platforms = node_platforms();
    const uint32_t seed = roll ? roll() : 0u;
    if (const auto pick = aoc::world::pick_corrupted_wilderness_respawn(
            body, grounded ? &world_ground() : nullptr, &platforms, towns, shrines, is_in_water, cfg, seed)) {
        aoc::world::CorruptionRespawnPoint out;
        out.respawn_record = aoc::world::kWildernessCorruptionRespawnRecord;
        out.zoi_record = 0;
        out.name = "Wilderness";
        out.point = pick->point;
        return out;
    }

    // Extreme fallback (e.g. death kilometres out in open ocean): pick the nearest static corruption point that still
    // respects the town and Emberspring clearance floor, so a corrupted player never falls back to an Emberspring.
    const double floor_town = std::min(cfg.min_town_distance_cm, cfg.min_clearance_floor_cm);
    const double floor_shrine = std::min(cfg.min_emberspring_distance_cm, cfg.min_clearance_floor_cm);
    const aoc::world::CorruptionRespawnPoint* best = nullptr;
    double best_dist = std::numeric_limits<double>::infinity();
    for (const auto& pt : corruption_respawns_.points()) {
        if (platforms.within_margin(pt.point[0], pt.point[1], floor_town)) continue;
        bool blocked = false;
        for (const auto& t : towns) {
            const double excl = std::max(0.0, t.radius_cm) + floor_town;
            const double dx = pt.point[0] - t.x_cm, dy = pt.point[1] - t.y_cm;
            if (dx * dx + dy * dy < excl * excl) { blocked = true; break; }
        }
        if (blocked) continue;
        for (const auto& s : shrines) {
            const double dx = pt.point[0] - s.x_cm, dy = pt.point[1] - s.y_cm;
            if (dx * dx + dy * dy < floor_shrine * floor_shrine) { blocked = true; break; }
        }
        if (blocked) continue;
        const double d = std::hypot(pt.point[0] - body[0], pt.point[1] - body[1]);
        if (d < best_dist) {
            best_dist = d;
            best = &pt;
        }
    }
    if (best) return *best;
    return std::nullopt;
}


/// The one grounding of a respawn's arrival (`aoc::world::grounded_arrival`)
/// both of the above share: `raw` is `kArrivalAboveCm` over `anchor_z`, the
/// height of what the player arrives at. With `collision.enabled` off it is
/// `raw`, not grounded.
aoc::world::ArrivalGround GameServer::grounded_respawn_arrival(const std::array<double, 3>& raw, double anchor_z) {
    if (!creature_ai().collision.enabled) {
        aoc::world::ArrivalGround kept;
        kept.at = raw;
        kept.floor_z = anchor_z;
        return kept;
    }
    return aoc::world::grounded_arrival(world_ground(), raw, anchor_z, aoc::world::EmberspringSet::kArrivalAboveCm,
                                        creature_ai().collision.spawn_search_cm,
                                        node_platforms().keeps(world_ground(), raw[0], raw[1], anchor_z));
}


/// The login rescue (`aoc::world::rescue_saved_position`): a character
/// whose checkpoint is stuck inside a solid or under the landscape within
/// 50 m of an Emberspring -- left there by an arrival this server put under
/// the ground before `emberspring_arrival` grounded it -- logs in at that
/// Emberspring's grounded arrival instead. Nothing is written here: the
/// rescued position is where the pawn opens, and its first grounded move
/// saves it as every move does, so a login that never gets that far leaves
/// the stored row as it was and is rescued again the next time. With
/// `collision.enabled` off, or no shrines, `saved` as it is. Asked under
/// `client_mu_`, as the landscape's heights must be (world/terrain_heights.h).
aoc::net::CharacterPosition GameServer::rescue_login_position(const std::string& char_id,
                                                  const aoc::net::CharacterPosition& saved) {
    if (!creature_ai().collision.enabled) return saved;
    const auto& shrines = emberspring_.goto_shrines().shrines;
    if (shrines.empty()) return saved;
    std::vector<aoc::world::ArrivalSite> sites;
    sites.reserve(shrines.size());
    for (const auto& shrine : shrines)
        sites.push_back({shrine.name, shrine.x_cm, shrine.y_cm, shrine.z_cm,
                         aoc::world::EmberspringSet::arrival(shrine)});
    const auto r = aoc::world::rescue_saved_position(world_ground(), node_platforms(), sites, saved,
                                                     aoc::world::EmberspringSet::kArrivalAboveCm,
                                                     creature_ai().collision.spawn_search_cm);
    if (r.why == aoc::world::StuckWhy::None || r.why == aoc::world::StuckWhy::NoData) return saved;
    const auto& site = sites[static_cast<size_t>(r.site)];
    if (!r.moved) {
        spdlog::warn("[Position] Rescue {}: ({:.0f}, {:.0f}, {:.0f}) is {} {:.0f} cm from the {} Emberspring, "
                     "whose arrival has no ground either; left where it is", char_id, saved[0], saved[1],
                     saved[2], aoc::world::describe(r.why), r.site_distance_cm, site.name);
        return saved;
    }
    spdlog::warn("[Position] Rescue {}: ({:.0f}, {:.0f}, {:.0f}) is {} {:.0f} cm from the {} Emberspring; "
                 "logging in at its arrival ({:.0f}, {:.0f}, {:.0f})", char_id, saved[0], saved[1], saved[2],
                 aoc::world::describe(r.why), r.site_distance_cm, site.name, r.to[0], r.to[1], r.to[2]);
    return r.to;
}


/// One step of a walk on the ground (docs/structure-collision.md, "Wired
/// in"): the walk has moved `walker.walk` to where it means to go this
/// step; this stands the creature where the ground lets it get to
/// (`aoc::world::step_creature`) -- on the floor a step up or down from
/// the last, never into a rock, a wall or a cliff, sliding along what
/// stands in its way (`collision.slide`) -- and puts the walk there too,
/// so its next step starts from where it really stands. One whose feet are
/// on no floor it can stand on within a step -- on a steep rock's top, a
/// placement kept in the open -- is put on the nearest one first. A
/// creature on a node town's own landscape (`on_node_platform`), or with
/// no floor near at all, is not stepped here: it walks the landscape's
/// heights, as before (`settle_height`), but a step that would carry its
/// body through a structure or end its feet inside a solid is refused
/// (`aoc::world::open_step`), and it stands, stuck, as against a wall.
/// `dt` feeds the walk's progress window (`GroundProgress`): one that gets
/// nowhere while something stands in its way is stalled.
GameServer::GroundOutcome GameServer::ground_walker_step(aoc::world::NpcCombatant& npc, NpcWalker& walker, double dt) {
    GroundOutcome out;
    const double from_x = npc.x, from_y = npc.y;
    const double to_x = walker.walk.x, to_y = walker.walk.y;
    const auto& rule = creature_ai().collision;
    if (rule.enabled) {
        const double standing = aoc::world::standing_height_of(npc.monster_definition);
        const bool still_there = walker.floor && walker.floor_at == std::array<double, 3>{npc.x, npc.y, npc.z};
        // The stride the dry run of a leg takes too (`aoc::world::ground_stride`): the step and the stuck rule.
        const auto stride = aoc::world::ground_stride(world_ground(), from_x, from_y, npc.z - standing, to_x, to_y,
                                                      npc_agent(npc), rule.slide, !on_node_platform(npc),
                                                      still_there ? &*walker.floor : nullptr);
        const auto& step = stride.step;
        walker.floor.reset();
        if (!step.known) {
            // The old way, on the landscape's heights -- but never through
            // a structure or into a solid. The stride the dry run of a leg
            // takes here too (`aoc::world::old_way_stride`).
            const auto old_way = aoc::world::old_way_stride(world_ground(), walker.walk, from_x, from_y, npc.z, standing,
                                                            npc_agent(npc));
            if (!old_way.open) {
                walker.walk.x = npc.x;
                walker.walk.y = npc.y;
                walker.walk.z = npc.z;
                out.obstructed = true;
                out.stuck = true;
                out.stop = old_way.stop;
                walker.ground_progress.note(dt, stride.asked, npc.x, npc.y, true);
                return out;
            }
        }
        if (step.known) {
            const double asked = stride.asked;
            npc.x = step.x;
            npc.y = step.y;
            npc.z = step.feet_z + standing;
            npc_combat_.moved(npc.actor_guid);
            walker.walk.x = npc.x;
            walker.walk.y = npc.y;
            walker.walk.z = npc.z;
            walker.floor = step.floor;
            walker.floor_at = {npc.x, npc.y, npc.z};
            out.known = true;
            out.obstructed = step.obstructed;
            // Stuck: it got nowhere.
            const double moved = stride.moved;
            out.stuck = stride.stuck;
            out.mesh = step.mesh;
            out.stop = step.stop;
            if (step.obstructed && dt > 0) {
                // The ground it covered, no faster than the walk goes.
                const double most = walker.walk.speed_cm_s * std::max(0.0, walker.walk.speed_scale);
                const double scale = moved / dt > most && moved > 0 ? most * dt / moved : 1.0;
                out.vx = (npc.x - from_x) / dt * scale;
                out.vy = (npc.y - from_y) / dt * scale;
            }
            walker.ground_progress.note(dt, asked, npc.x, npc.y, step.obstructed);
            return out;
        }
    }
    npc.x = to_x;
    npc.y = to_y;
    settle_height(npc, walker.walk, from_x, from_y);
    // After the height too: `moved` also tells how far it stands from its placement (NpcCombatWorld::drifted).
    npc_combat_.moved(npc.actor_guid);
    return out;
}


/// A walk home or a leash walk the ground has held -- stuck, or stalled
/// where it slides back and forth -- for `collision.stuck_home_seconds`
/// gives up on the way: the creature stands where it was going (the end of
/// its route), told with one update at rest and no handle 31, as a respawn
/// is, and its arrival does what it does (`arrive_at_leash_point`,
/// `arrive_home`). Nothing else would bring it home: its footsteps are the
/// way it came, and the way it came is what it cannot walk back (SERVER).
/// Where it was going is placed on the ground first, as a spawn point is
/// (`aoc::world::place_spawn`): a leash point is where the fight began,
/// and is never stood in a rock -- but for a creature a table kept on a
/// floor neither file has (`platform_kept`), which stands where it was
/// going as it is: `place_spawn` would lift a point on the Ursine Caves'
/// floor onto the hill over it (`aoc::world::set_down_spawn`). True when it
/// did; the caller lets the walker go.
bool GameServer::ground_gives_up(aoc::world::NpcCombatant& npc, NpcWalker& walker, std::chrono::steady_clock::time_point now) {
    if (!(walker.leash || walker.home) || walker.ground_blocked_since == std::chrono::steady_clock::time_point{})
        return false;
    const double held = std::chrono::duration<double>(now - walker.ground_blocked_since).count();
    if (held < creature_ai().collision.stuck_home_seconds) return false;
    auto to = walker.path.empty()
        ? aoc::world::WalkPoint{walker.walk.goal_x, walker.walk.goal_y, walker.walk.goal_z}
        : walker.path.back();
    if (creature_ai().collision.enabled) {
        const auto placed = aoc::world::set_down_spawn(world_ground(), to.x, to.y, to.z,
                                                       aoc::world::standing_height_of(npc.monster_definition),
                                                       npc_agent(npc), creature_ai().collision.spawn_search_cm,
                                                       on_node_platform(npc), platform_kept(npc));
        if (placed.known) {
            to.x = placed.x;
            to.y = placed.y;
            to.z = placed.z;
        }
    }
    npc.x = to.x;
    npc.y = to.y;
    npc.z = to.z;
    npc_combat_.moved(npc.actor_guid);
    const double yaw = walker.walk.stop_yaw_deg.value_or(walker.walk.yaw_deg);
    npc_facing_[npc.actor_guid] = yaw;
    npc.moving = false;
    send_npc_movement_to_watchers(npc, yaw, 0, 0, NpcMoveOptions{.reliable = true});
    spdlog::info("[Movement] {} could not walk {} for {:.1f} s: it stands where it was going, at ({:.0f}, {:.0f}, "
                 "{:.0f})", npc.id, walker.leash ? "to its leash point" : "home", held, npc.x, npc.y, npc.z);
    if (walker.leash) arrive_at_leash_point(npc);
    if (walker.home) arrive_home(npc);
    return true;
}

void GameServer::snap_return_walker_to_destination(aoc::world::NpcCombatant& npc, const NpcWalker& walker,
                                                   std::string_view reason) {
    auto to = walker.path.empty()
        ? aoc::world::WalkPoint{walker.walk.goal_x, walker.walk.goal_y, walker.walk.goal_z}
        : walker.path.back();
    if (creature_ai().collision.enabled) {
        const auto placed = aoc::world::set_down_spawn(world_ground(), to.x, to.y, to.z,
                                                       aoc::world::standing_height_of(npc.monster_definition),
                                                       npc_agent(npc), creature_ai().collision.spawn_search_cm,
                                                       on_node_platform(npc), platform_kept(npc));
        if (placed.known) {
            to.x = placed.x;
            to.y = placed.y;
            to.z = placed.z;
        }
    }
    npc.x = to.x;
    npc.y = to.y;
    npc.z = to.z;
    npc_combat_.moved(npc.actor_guid);
    const double yaw = walker.walk.stop_yaw_deg.value_or(walker.walk.yaw_deg);
    npc_facing_[npc.actor_guid] = yaw;
    npc.moving = false;
    send_npc_movement_to_watchers(npc, yaw, 0, 0, NpcMoveOptions{.reliable = true});
    spdlog::info("[Movement] {} {} ({}): placed at ({:.0f}, {:.0f}, {:.0f})",
                 npc.id, walker.leash ? "snaps to its leash point" : "snaps home",
                 reason, npc.x, npc.y, npc.z);
    if (walker.leash) arrive_at_leash_point(npc);
    if (walker.home) arrive_home(npc);
}


/// The words `!nudge` and `!walk` share. Numbers go to `numbers` in the
/// order given; anything else unknown is an error message.
std::string GameServer::parse_move_words(const ChatCommandInvocation& in, NpcMoveOptions& how,
                                    std::vector<double>& numbers) {
    for (const auto& word : in.arguments) {
        const auto lower = aoc::world::MonsterCatalog::lower(word);
        if (lower == "reliable") { how.reliable = true; continue; }
        if (lower == "h2") { how.replicate_movement = true; continue; }
        if (lower == "h31") { how.server_time = true; continue; }
        char* end = nullptr;
        const double value = std::strtod(word.c_str(), &end);
        if (end == word.c_str() || *end != '\0' || !std::isfinite(value))
            return "Unknown word \"" + word + "\"";
        numbers.push_back(value);
    }
    return {};
}


/// Whether `npc` is a GM spawn made from this connection, the only kind
/// stage 1 moves. A bot's body, or any spawn on a server with no world
/// population (the queue path of `spawn_for_gm`), is opened here and
/// nowhere else, so its channel means it here and its position is this
/// connection's to change; a GM's creature-class spawn, `!spawn` template
/// and training dummy stand in the world for everyone,
/// and the gates (`watching`, the fight's) never ask this of it -- here it
/// only says this connection spawned it, and a move of it goes to every
/// viewer (`send_npc_movement_with_watchers`). A roster NPC is not one
/// either -- whether a given connection opened it is not recorded.
/// A new handshake clears `gm_spawned` (ClientState) and does not reopen
/// what was in it, so this also says the creature is still open.
bool GameServer::opened_here(const ClientState& cs, const aoc::world::NpcCombatant& npc) const {
    return cs.gm_spawned.count(npc.id) != 0;
}


/// Whether a GM stood this creature up (`gm_spawn_book_`), rather than
/// the population or the roster -- a creature-class spawn standing in the
/// population as much as a queued one. Under `client_mu_`.
bool GameServer::gm_spawn(const aoc::world::NpcCombatant& npc) {
    return gm_spawn_book_.stands(npc.id);
}


/// What `!despawn`, `!clear` and `!bot remove` (`remove_body`) all do to a
/// GM spawn, so that a creature leaves the board one way whoever asked:
/// takes one GM-spawned creature off the board entirely, by its placement
/// id ("gm-N"). Not a kill and not an expiry -- the whole
/// `NpcCombatant` goes at once, its status effects with it
/// (`NpcCombatWorld::forget`, world/npc_combat.h), so nothing fires a
/// removal-reason list for them the way `expired()` would.
///
/// A creature-class spawn stands in the world population (`spawn_for_gm`):
/// it goes the way a dev API creature does (`retire_placed_creature`),
/// closed Destroyed on every connection that has it open, its combat
/// state, AI, zone and NetGUID block let go.
///
/// Anything else is opened on its spawner's connection alone, and is
/// closed on every connection that has it open
/// (`close_or_abandon_population_channel`, game_server.h), the same close
/// a population creature leaving someone's view gets
/// (`drop_population_views`, monster_population.inl). A GM spawn's channel
/// is drawn from `cs.population_channels` too now (`drain_gm_spawns`,
/// fix/gm-spawn-channels), so `channel_for` finds it there like any other
/// population actor, and the "hand the index back to the pool" half of the
/// shared close really does give it back
/// (`PopulationChannelPool::release`, net/npc/population_channels.h) --
/// that give-back is what the fix depends on, not a no-op: a close path
/// that stopped going through this function would leave the channel
/// closing forever.
///
/// The archetype name for the reply, or nothing for an id this process
/// holds no record of at all -- already despawned, or never spawned
/// here. Under `client_mu_`, as every chat command runs
/// (`handle_chat_message`).
std::optional<std::string> GameServer::take_gm_spawn_off(const std::string& id) {
    uint64_t actor = 0;
    uint32_t bound_channel = 0;
    std::string archetype;
    if (const auto* npc = npc_combat_.find_id(id)) {
        actor = npc->actor_guid;
        bound_channel = npc->channel;
        archetype = npc->archetype;
    }
    // Takes the placement off the book -- out of the queue too, if the
    // combat tick has not opened it yet (drain_gm_spawns re-checks
    // `stands()` right before it would open one, so nothing about this
    // id is left half-done between this call and the tick's next pass).
    const auto removed = gm_spawn_book_.despawn(id);
    if (archetype.empty()) archetype = removed.archetype;
    if (!removed.found && !actor) return std::nullopt;   // no record of this id at all
    const bool placed = actor && population_actors_.count(actor);
    // Every connection with `id` in `gm_spawned` loses it here, whether
    // or not there is an actor to close. `spawn_for_gm` inserts into
    // `cs.gm_spawned` at queue time, before the combat tick opens
    // anything, so a despawn landing first (`actor` still 0) has to
    // clear it too: left only inside the `actor` branch below, as it
    // used to be, a despawn of a still-queued spawn reported success but
    // never touched `gm_spawned`, and a later `!despawn`/`!despawn all`
    // found no record of the id at all (the book already forgot it,
    // above) and left it there for good.
    for (auto& [other_key, other] : clients_) {
        const auto found = other.gm_spawned.find(id);
        if (found == other.gm_spawned.end()) continue;
        // A world creature is closed below, on every connection that has it, not on its spawner's alone.
        if (actor && !placed)
            close_or_abandon_population_channel(other, other_key, channel_for(other, actor, bound_channel), actor);
        other.gm_spawned.erase(found);
    }
    if (placed) {
        retire_placed_creature(actor, "a GM's !despawn");
        return archetype;
    }
    if (actor) {
        npc_walkers_.erase(actor);
        ambient_walk_.forget(actor);
        unindex_patrol_route(actor);
        npc_leash_.forget(actor);
        npc_facing_.erase(actor);
        npc_aggro_.forget(actor);
        npc_aggro_.forget_ignores(actor);
        forget_creature_ai(actor);
        npc_combat_.forget(actor);
    }
    return archetype;
}


/// A GM's spawn that has left the world by any road but `take_gm_spawn_off`
/// (its corpse retired on its clock, `retire_population_corpse`): off the
/// book, and off every connection's `gm_spawned` and `last_spawned_monster`.
/// A second call, or one after a `!despawn`, finds nothing to do.
void GameServer::forget_gm_spawn(const std::string& id) {
    gm_spawn_book_.despawn(id);
    for (auto& [key, other] : clients_) {
        other.gm_spawned.erase(id);
        if (other.last_spawned_monster == id) other.last_spawned_monster.clear();
    }
}


/// `!despawn`: `take_gm_spawn_off`, and what only a `!despawn` adds. A bot's body is an ordinary GM spawn, so `!despawn` reaches
/// it: the bot goes off the roster with its body, as `!clear` does (`remove_spawn`); left there it would still be listed and
/// would refuse its own name to `!bot spawn`. Not done inside `take_gm_spawn_off`: `!bot look` takes bodies off while it walks
/// the roster, and `!clear` takes the roster entry off itself.
std::optional<std::string> GameServer::despawn_gm_creature(const std::string& client_key, const std::string& id) {
    const auto archetype = take_gm_spawn_off(id);
    if (!archetype) return std::nullopt;
    bots_.body_gone(id);
    spdlog::info("[GM] {}: despawned {}{}", client_key, id, archetype->empty() ? "" : " (" + *archetype + ")");
    return archetype;
}


/// The creature a movement command acts on: the one this connection last
/// asked `!spawnmonster` for -- its position is known, it stands on the
/// GM's own ground and its channel is this connection's -- or else the
/// nearest living GM spawn opened here within 20 m. `how_found` says
/// which, or why there is none.
aoc::world::NpcCombatant* GameServer::movement_subject(ClientState& cs, std::string& how_found) {
    if (!cs.last_spawned_monster.empty()) {
        if (auto* npc = npc_combat_.mutable_find_id(cs.last_spawned_monster)) {
            if (npc->alive() && opened_here(cs, *npc) && channel_for(cs, npc->actor_guid, npc->channel)) {
                how_found = "the last !spawnmonster";
                return npc;
            }
            how_found = !npc->alive() ? "is dead" : !opened_here(cs, *npc) ? "is not open here"
                                                                           : "has no channel here";
        }
        if (how_found.empty()) how_found = "is not open yet";
        how_found = cs.last_spawned_monster + " " + how_found + "; ";
    }
    if (!cs.position_current) {
        how_found += "the server does not know where you are standing yet";
        return nullptr;
    }
    const auto& at = *cs.position_current;
    aoc::world::NpcCombatant* nearest = nullptr;
    double best = kMoveSearchCm;
    for (const auto& [actor, npc] : npc_combat_.nearby(at[0], at[1], kMoveSearchCm)) {
        if (!npc.alive() || !opened_here(cs, npc) || !channel_for(cs, actor, npc.channel)) continue;
        const double distance = std::sqrt((npc.x - at[0]) * (npc.x - at[0]) +
                                          (npc.y - at[1]) * (npc.y - at[1]) +
                                          (npc.z - at[2]) * (npc.z - at[2]));
        if (distance > best) continue;
        best = distance;
        nearest = npc_combat_.mutable_find(actor);
    }
    if (!nearest) {
        how_found += "no living GM spawn opened here within 20 m";
        return nullptr;
    }
    how_found += fmt::format("the nearest GM spawn opened here, {:.1f} m away", best / 100.0);
    return nearest;
}


/// The way a creature faces: what the last update said, else what its
/// placement opened it with (`home_of`) -- 180 for every GM spawn
/// (`spawn_for_gm`), the imported yaw for a population creature.
double GameServer::npc_facing(const aoc::world::NpcCombatant& npc) {
    if (const auto yaw = caravans_.wagon_yaw_deg(npc.actor_guid)) return *yaw;
    if (const auto it = npc_facing_.find(npc.actor_guid); it != npc_facing_.end()) return it->second;
    // A population creature's placement yaw straight off its entry: the
    // sight cone asks this of every idle creature on every scan
    // (`tick_npc_attacks`), and `home_of` copies the placement and reads
    // the heights file for a z this does not need.
    if (const auto it = population_actors_.find(npc.actor_guid); it != population_actors_.end())
        return it->second.placement.yaw_deg;
    if (const auto home = home_of(npc)) return home->yaw_deg;
    return 0.0;
}


/// One movement update for `npc` at where the server now has it, to one
/// connection, on that connection's channel for it. Under `client_mu_`.
bool GameServer::send_npc_movement(ClientState& cs, const std::string& client_key,
                       const aoc::world::NpcCombatant& npc, double yaw_deg, double vx, double vy,
                       const NpcMoveOptions& how, size_t* bits) {
    const auto channel = channel_for(cs, npc.actor_guid, npc.channel);
    if (!channel) return false;
    aoc::protocol::emit::BunchWriter block;
    std::optional<aoc::protocol::emit::RepRootMotion> root_motion;
    try {
        // Handle 31: seconds on a steady clock since this connection's
        // state was made (`ClientState::movement_clock_began`). The client
        // reads only the difference between two stamps of one actor
        // (SmoothCorrection, protocol-ref), and every actor it
        // holds was opened on this connection, so what the clock counts
        // from does not matter, only that it never goes back -- a stamp
        // behind the last one snaps the creature to where it is -- and
        // that it stays small: the client rounds its own smoothing clock
        // to a float every frame (protocol-ref), which past 2^18 s steps
        // in 31.25 ms (retail's own stamps read 373 440 s). The server's
        // uptime would get there in three days; a connection does not
        // (docs/creature-ai.md, "Smoothing"). Never the clock `!time`
        // moves, nor wall time.
        const std::optional<float> stamp = how.server_time ? std::optional<float>(cs.movement_stamp()) : std::nullopt;
        // Handle 67 on every update, moving or at rest: the client's own
        // `Moving` needs a non-zero `CurrentMovementInput` alongside a
        // non-zero velocity (docs/replicated-movement.md, "Handle 67 is
        // half of `Moving`"). Forward (1) whenever this update moves at
        // all -- a walk's own yaw always faces its travel direction, so
        // the local forward axis is always the true one -- and 0 at
        // rest. Sent on *every* update rather than only on change as
        // retail does: an unreliable bunch this server does not resend
        // cannot be trusted to land the one update that turns it on, at
        // the cost of the 12 bits handle 67 always takes now.
        const uint8_t movement_input = (vx != 0.0 || vy != 0.0) ? 1 : 0;
        // While the creature's swing plays a root-motion montage the update carries RepRootMotion, at the place this
        // update says (`NpcRootMotionFeed::attach`; docs/creature-lunges.md, "Root motion on the wire"). The block takes the
        // same values the movement writer does, and that writer (`NpcEmitter::rep_movement`) refuses a non-finite one or one
        // beyond 10^7, a stricter limit than the block's own (`write_rep_root_motion`, 10^12): no update is lost to the
        // block that was not lost without it. The clock is read here, at the send, as handle 31's stamp is.
        root_motion = npc_root_motion_.attach(npc.actor_guid, client_key, std::chrono::steady_clock::now(), npc.x, npc.y,
                                              npc.z, yaw_deg, vx, vy, how.vz);
        block = aoc::net::NpcEmitter::movement_update(npc.x, npc.y, npc.z, yaw_deg, vx, vy, how.vz,
                                                      how.replicate_movement, stamp,
                                                      how.movement_input_override.value_or(movement_input), nullptr,
                                                      how.replicated_mode, root_motion ? &*root_motion : nullptr);
    } catch (const std::exception& ex) {
        spdlog::warn("[Movement] {}: no update built: {}", npc.id, ex.what());
        return false;
    }
    if (bits) *bits = block.bit_pos();
    // The update that names the montage (the first block a watcher gets of a swing) goes reliable whatever the walk says:
    // an unreliable bunch is not resent, and a watcher that never got the montage uses none of the swing's blocks after it
    // (docs/creature-lunges.md, "Root motion on the wire"). The same reason as handle 67 on every update, above.
    const bool reliable = how.reliable || (root_motion && root_motion->animation.has_value());
    return reliable ? send_reliable_blocks(cs, cs.addr, client_key, channel, block)
                    : send_unreliable_block(cs, cs.addr, client_key, channel, block);
}


/// A GM's move of `npc` (`!walk`, `!nudge`): to the GM's own connection, as
/// `send_npc_movement`, and the same update to every other connection that
/// watches it (`watching`) -- everyone it is open to, for a creature-class
/// spawn standing in the world; nobody else, for one opened on its spawner
/// alone. The GM's own send is what it answers, and what the command's
/// counts and rollback follow. Under `client_mu_`.
bool GameServer::send_npc_movement_with_watchers(ClientState& cs, const std::string& key, const aoc::world::NpcCombatant& npc,
                                     double yaw_deg, double vx, double vy, const NpcMoveOptions& how,
                                     size_t* bits) {
    const bool sent = send_npc_movement(cs, key, npc, yaw_deg, vx, vy, how, bits);
    for (auto& [other_key, other] : clients_)
        if (&other != &cs && watching(other, npc)) send_npc_movement(other, other_key, npc, yaw_deg, vx, vy, how);
    return sent;
}


/// The way a fight's walker faces: the way it walks, except a step back,
/// which walks straight away from the player it keeps facing.
double GameServer::walker_facing(const NpcWalker& walker) {
    if (walker.push) return walker.push_facing_deg;
    return walker.back ? std::fmod(walker.walk.yaw_deg + 180.0, 360.0) : walker.walk.yaw_deg;
}


/// Whether a creature is on the move, as its last movement update said
/// (`NpcCombatant::moving`, what `IsMoving(GetTarget())` reads:
/// `Rogue_Caltrops_Tick` bites only what walks through the field;
/// playtest 8ddb21fc).
void GameServer::set_npc_moving(uint64_t actor, bool moving) {
    if (auto* combatant = npc_combat().mutable_find(actor)) combatant->moving = moving;
}


std::string GameServer::describe_move(const NpcMoveOptions& how) {
    return std::string(how.reliable ? "reliable" : "unreliable") +
           (how.replicate_movement ? ", with h2" : "") + (how.server_time ? ", with h31" : "");
}


/// The shape of every update a fight's own walk, stop or turn sends:
/// unreliable while it moves and reliable at rest
/// (`send_npc_movement_to_watchers`), and stamped with handle 31 while
/// `smoothing.server_time` is on (config/creature-ai.json), as retail
/// stamps 6067 of the 6124 NPC movement updates in its captures. The
/// client's Linear smoothing spreads each update over the time between
/// its stamp and the last one; with no stamp that time is nothing and
/// the creature is drawn where each update lands, standing still in
/// between (docs/creature-ai.md, "Smoothing"). Not for a teleport --
/// `respawn_at_home`, `teleport_struck` -- which goes unstamped: the
/// client then keeps the last stamp, and a creature that was standing
/// is put on the new spot at once instead of slid there, idle, over as
/// much as the 1.5 s since its last stamp.
GameServer::NpcMoveOptions GameServer::fight_update(bool reliable) const {
    NpcMoveOptions how;
    how.reliable = reliable;
    how.server_time = creature_ai().smoothing.server_time;
    return how;
}


void GameServer::tick_npc_movement() {
    if (npc_walkers_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    const bool has_tank_wall = tank_wall_standing();
    step_census_.say_each_minute(now, npc_walkers_.size());
    for (auto it = npc_walkers_.begin(); it != npc_walkers_.end();) {
        const auto actor = it->first;
        auto& walker = it->second;
        auto* npc = npc_combat_.mutable_find(actor);
        // The fight's own walks move the creature for everyone who has it
        // open; a GM's `!walk`, below, is shown on the GM's connection.
        if (walker.chase || walker.home || walker.leash || walker.lunge || walker.back || walker.push ||
            walker.ambient || walker.move_to) {
            if (!npc) { it = npc_walkers_.erase(it); continue; }
            constexpr uint8_t kMoveNavWalkingPacked = 10;  // MOVE_NavWalking (2) | 8
            constexpr uint8_t kMoveFallingPacked = 11;     // MOVE_Falling (3) | 8
            const auto walker_update = [&](bool reliable, bool moving_step) {
                auto how = fight_update(reliable);
                if (walker.lunge_falling) {
                    how.replicated_mode = moving_step ? kMoveFallingPacked : kMoveNavWalkingPacked;
                }
                return how;
            };
            if (!npc->alive()) {
                // A stop: reliable (see send_npc_movement_to_watchers).
                // A parked chase already stands where its stop put it.
                if (!walker.walk.parked)
                    send_npc_movement_to_watchers(*npc, walker_facing(walker), 0, 0, walker_update(true, false));
                set_npc_moving(actor, false);
                it = npc_walkers_.erase(it);
                continue;
            }
            // A parked chase (`chase.park_at_arrival`) stands where it
            // stopped, sends nothing and moves nothing -- not even its
            // height, nor the yaw it faces, which `face_target` turns --
            // until the chase aims it past its stop again (`aim_walk`).
            // Its clock is kept current, so its first step then is one
            // tick's, not a quarter of a second's jump.
            if (walker.walk.parked) {
                walker.last_step = now;
                ++it;
                continue;
            }
            // A lunge window's own override velocity replaces the
            // creature's (docs/creature-lunges.md, "No slow-down"), so
            // neither a snare nor `MoveSpeedMult` scales it -- a scale of
            // one -- and a movement lock stops it where `lunge` sees it,
            // before its walker is stepped again, the way `stop_chase`
            // does for a locked chase. Every other walk goes at the share
            // `fight_walk_scale` leaves it, and a share of nothing holds it
            // where it stands, with one update at rest so no client
            // carries it on; the walk goes on from there when the lock
            // runs out. A push is a force on the creature, not its own
            // walk: no share of its speed slows or holds it either.
            float scale = 1.0f;
            if (!walker.lunge && !walker.push) scale = fight_walk_scale(walker, *npc, now);
            if (!(scale > 0)) {
                // A stop: reliable (see send_npc_movement_to_watchers).
                if (!walker.held) {
                    const double stop_yaw = npc_rotation_locked(*npc, now, effect_records(), crowd_control_records())
                        ? npc_facing(*npc)
                        : walker_facing(walker);
                    send_npc_movement_to_watchers(*npc, stop_yaw, 0, 0, fight_update(true));
                }
                set_npc_moving(actor, false);
                walker.held = true;
                walker.sent_move = {};   // the client has it at rest: the next moving update goes out (`move_thin`)
                walker.last_step = now;
                ++it;
                continue;
            }
            walker.held = false;
            walker.walk.speed_scale = scale;
            // Check control effects every pass, so a new movement lock sends its stop immediately. Only the path and ground
            // work follows the update cadence: four ground steps per update sent were the movement part's cost live
            // (2026-11-02, 50 players, 40 % of the combat loop). A step covers the same ground by the clock, probes it every
            // kGroundProbeCm and stops at the same point. Lunge, step back and push keep their per-pass timed windows.
            if ((walker.ambient || walker.chase || walker.home || walker.leash || walker.move_to) &&
                now - walker.last_step < kWalkStepEvery) {
                ++it;
                continue;
            }
            // Stuck against something the ground puts in its way
            // (`ground_walker_step`): its stop went out when it stuck, and
            // its step is tried again once an update period, not every
            // tick -- a walk home gives up on the way after
            // `collision.stuck_home_seconds` (`ground_gives_up`).
            if (walker.ground_stuck && now < walker.ground_retry_at) {
                walker.last_step = now;
                if (ground_gives_up(*npc, walker, now)) it = npc_walkers_.erase(it);
                else ++it;
                continue;
            }
            const double dt = std::chrono::duration<double>(now - walker.last_step).count();
            walker.last_step = now;
            // A push covers the ground its own path covered over the same
            // time (`aoc::combat::push_path`), so it goes fast and then
            // brakes, and arrives where the path ends. A step with no time
            // keeps the pace it had: none would read as arrived.
            if (walker.push && dt > 0) {
                const double since = std::chrono::duration<double>(now - walker.push_started).count();
                walker.walk.speed_cm_s = (walker.push_path.travelled_at(since)
                                          - walker.push_path.travelled_at(since - dt)) / dt;
            }
            // A wall placed after this route was planned is still in the way.
            // The detour reads the creature and the points still ahead.
            if (has_tank_wall) {
                std::vector<aoc::world::WalkPoint> ahead{
                    {walker.walk.goal_x, walker.walk.goal_y, walker.walk.goal_z}};
                ahead.insert(ahead.end(), walker.path.begin(), walker.path.end());
                detour_walk_around_walls(*npc, ahead);
                aoc::world::take_detour(walker.walk, walker.path, ahead, walker.lunge || walker.back);
            }
            // A route of several legs, or -- its path empty -- the one
            // straight walk, to the bit (`aoc::world::step_walk_path`);
            // then the ground: where the step really gets it, over the
            // floors and round the solids (`ground_walker_step`).
            const auto step = aoc::world::step_walk_path(walker.walk, walker.path, walker.final_stop_short_cm, dt);
            const bool was_stuck = walker.ground_stuck;
            const auto ground = ground_walker_step(*npc, walker, dt);
            step_census_.count(walker);
            // Still stuck, it keeps the way `face_target` turned it to
            // its target, rather than the way its route leg points.
            if (!(ground.stuck && was_stuck)) npc_facing_[actor] = walker_facing(walker);
            // Where it stood, for the way back (world/npc_footsteps.h): a
            // chase's, a lunge's and a step back's steps, never the way
            // back's own.
            if ((walker.chase || walker.lunge || walker.back) && creature_ai().leash_walk.along_footsteps)
                npc_footsteps_[actor].record(npc->x, npc->y, npc->z, creature_ai().footstep_rule());
            // Stuck: one stop, said once, and nothing more until it moves
            // again; moving again, its first step goes out at once.
            bool send_now = false;
            if (ground.stuck) {
                walker.ground_retry_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(aoc::world::NpcWalk::kUpdatePeriod));
                if (!walker.ground_stuck) {
                    walker.ground_stuck = true;
                    send_npc_movement_to_watchers(*npc, walker_facing(walker), 0, 0, walker_update(true, false));
                    walker.sent_move = {};   // the client has it at rest: the next moving update goes out (`move_thin`)
                    set_npc_moving(actor, false);
                    spdlog::info("[Movement] {} is stopped by {} at ({:.0f}, {:.0f}, {:.0f}){}", npc->id,
                                 aoc::world::ground_stop_words(ground.stop, ground.mesh, structures()), npc->x, npc->y, npc->z,
                                 walker.chase ? ": it has no way on to its target" : "");
                }
            } else if (walker.ground_stuck) {
                walker.ground_stuck = false;
                send_now = !step.stopped;
            }
            if (walker.ground_blocked()) {
                if (walker.ground_blocked_since == std::chrono::steady_clock::time_point{})
                    walker.ground_blocked_since = now;
            } else {
                walker.ground_blocked_since = {};
            }
            // A lunge, a step back or a push that runs into something ends there.
            if (ground.stuck && (walker.lunge || walker.back || walker.push)) {
                if (walker.lunge) npc_aggro_.lunge_arrived(actor, walker.lunge_ends_at);
                if (walker.push) end_push(*npc, walker, "is stopped by the ground");
                it = npc_walkers_.erase(it);
                continue;
            }
            // An ambient leg that runs into something gives up quietly: its stop went out above, it stands where it is, and
            // a wander drops its route and builds it again, from where the stop left it, at its next leg due after the retry wait
            // (R4, `AmbientWalkService::leg_ended`); a patrol turns round and walks back from the waypoint behind the failed one
            // (`AmbientRule::end_chain`).
            if (ground.stuck && walker.ambient) {
                // The chain's points behind the one it ran into: the path also holds navmesh corners, which are no points
                // (`NpcWalker::ambient_chain`).
                const std::size_t queued = std::min(walker.path.size(), walker.ambient_chain - 1);
                it = npc_walkers_.erase(it);
                ambient_walk_.leg_ended(actor, false, ambient_now_s(), queued);
                continue;
            }
            if (ground_gives_up(*npc, walker, now)) {
                it = npc_walkers_.erase(it);
                continue;
            }
            if (step.stopped && (walker.leash || walker.home)) {
                const auto goal = walker.path.empty()
                    ? aoc::world::WalkPoint{walker.walk.goal_x, walker.walk.goal_y, walker.walk.goal_z}
                    : walker.path.back();
                const double arrival_cm =
                    walker.path.empty() ? walker.walk.stop_short_cm : walker.final_stop_short_cm;
                const auto snap = aoc::world::LeashReturnPolicy::needs_destination_snap({
                    .is_return_walk = true,
                    .step_arrived = step.arrived,
                    .ground_stuck = walker.ground_stuck,
                    .x_cm = npc->x,
                    .y_cm = npc->y,
                    .z_cm = npc->z,
                    .goal_x_cm = goal.x,
                    .goal_y_cm = goal.y,
                    .goal_z_cm = goal.z,
                    .arrival_cm = arrival_cm,
                });
                if (snap.snap) {
                    snap_return_walker_to_destination(*npc, walker, snap.reason);
                    it = npc_walkers_.erase(it);
                    continue;
                }
            }
            if ((step.send || send_now) && !walker.ground_stuck) {
                // The last one is a stop: reliable (see
                // send_npc_movement_to_watchers); every one before it is
                // a moving step, unreliable as retail's own updates are.
                // A step the ground turned or shortened goes out at the
                // velocity of the ground it covered. With `move_thin`, a
                // moving update that says nothing new is left out
                // (world/move_thin.h `move_update_needed`).
                const double vx = ground.obstructed ? ground.vx : step.vx;
                const double vy = ground.obstructed ? ground.vy : step.vy;
                const double now_s = std::chrono::duration<double>(now.time_since_epoch()).count();
                if (step.stopped) {
                    send_npc_movement_to_watchers(*npc, walker_facing(walker), 0, 0, walker_update(true, false));
                    walker.sent_move = {};   // the client has it at rest: the next moving update goes out (`move_thin`)
                } else if (!config_.combat.move_thin || npc_root_motion_.active(actor, now) ||
                           aoc::world::move_update_needed(walker.sent_move, npc->x, npc->y, vx, vy, now_s)) {
                    send_npc_movement_to_watchers(*npc, walker_facing(walker), vx, vy, walker_update(false, true));
                    walker.sent_move = {npc->x, npc->y, vx, vy, now_s, true};
                } else if (walker.lunge) {
                    send_npc_movement_to_watchers(*npc, walker_facing(walker), vx, vy, walker_update(false, true));
                    walker.sent_move = {npc->x, npc->y, vx, vy, now_s, true};
                }
                set_npc_moving(actor, !step.stopped && (vx != 0.0 || vy != 0.0));
            }
            if (!step.stopped) { ++it; continue; }
            // A chase that arrives is in reach, and the tick swings next;
            // a leash that arrives is reset here, before the walker goes
            // (`arrive_at_leash_point`, below); a lunge that arrives has
            // used its window, which is not started again
            // (`NpcAggro::lunge_arrived`).
            // A chase's arrival is said, with its height: where a creature
            // ends up standing is the first thing to read when one is seen
            // off the ground (docs/creature-ai.md). The leash's and the
            // walk home's own lines say theirs (`arrive_at_leash_point`,
            // `arrive_home`).
            if (walker.ambient) {
                spdlog::debug("[Movement] {} {} at ({:.0f}, {:.0f}, {:.0f})", npc->id,
                              step.arrived ? "walked to its point" : "ran out of time on its leg", npc->x, npc->y, npc->z);
                // 0 when it arrived: only the last leg stops; corners are no chain points (`NpcWalker::ambient_chain`)
                const std::size_t queued = std::min(walker.path.size(), walker.ambient_chain - 1);
                it = npc_walkers_.erase(it);
                ambient_walk_.leg_ended(actor, step.arrived, ambient_now_s(), queued);
                continue;
            }
            if (walker.chase)
                spdlog::info("[Movement] {} {} at ({:.0f}, {:.0f}, {:.0f})", npc->id,
                             walker.ends_at_target ? "caught up" : "stops where the walked ground ends",
                             npc->x, npc->y, npc->z);
            else if (walker.push)
                end_push(*npc, walker, "comes to rest");
            else
                spdlog::debug("[Movement] {} {} at ({:.0f}, {:.0f}, {:.0f})", npc->id,
                              walker.leash ? "reaches its leash point" : walker.lunge ? "lunges to a stop"
                              : walker.back ? "stepped back" : "is home",
                              npc->x, npc->y, npc->z);
            if (walker.leash) arrive_at_leash_point(*npc);
            if (walker.home) arrive_home(*npc);
            if (walker.lunge) npc_aggro_.lunge_arrived(actor, walker.lunge_ends_at);
            // A chase that reached its stop -- not one out of time --
            // parks there, its one stop sent above, rather than going and
            // being started again on the next tick with a stop of its own
            // (hotfix 2 stage 3 M2: retail's MoveToTarget runs on at its
            // arrival). The chase re-aims it every tick (`grounded_chase`,
            // `chase`), and it runs again once its target is
            // `chase.resume_beyond_cm` past its stop.
            if (walker.chase && step.arrived && creature_ai().chase.park_at_arrival) {
                aoc::world::park_walk(walker.walk, creature_ai().chase.resume_beyond_cm);
                ++it;
                continue;
            }
            it = npc_walkers_.erase(it);
            continue;
        }
        auto* cs = clients_.find(walker.client_key);
        if (!npc || !cs || cs->phase < ClientState::CONNECTED) {
            spdlog::info("[Movement] walk of {:#x} dropped: {}", actor, npc ? "its connection is gone" : "the creature is gone");
            it = npc_walkers_.erase(it);
            continue;
        }
        // The test `movement_subject` made when the walk began, again every
        // step: a new handshake on the same connection clears `gm_spawned`
        // and does not reopen the creature, and a walk left running would
        // send up to sixteen unreliable bunches a second, for up to 30 s,
        // on a channel the client no longer has -- which UE drops as an
        // unreliable bunch before open, leaving the whole packet un-acked.
        if (!opened_here(*cs, *npc) || !channel_for(*cs, actor, npc->channel)) {
            spdlog::info("[Movement] walk of {} dropped: it is no longer open on {}", npc->id, walker.client_key);
            it = npc_walkers_.erase(it);
            continue;
        }
        if (!npc->alive()) {
            // Killed mid-walk: one update at rest where it fell, so the
            // client does not carry the corpse on along its velocity.
            send_npc_movement_with_watchers(*cs, walker.client_key, *npc, walker.walk.yaw_deg, 0, 0, walker.how);
            spdlog::info("[Movement] {} died walking, at ({:.0f}, {:.0f})", npc->id, npc->x, npc->y);
            it = npc_walkers_.erase(it);
            continue;
        }
        const double dt = std::chrono::duration<double>(now - walker.last_step).count();
        walker.last_step = now;
        const auto step = aoc::world::step_walk(walker.walk, dt);
        // Over the floors and round the solids, as a fight's walk goes
        // (`ground_walker_step`); one the ground stops ends there.
        const auto ground = ground_walker_step(*npc, walker, dt);
        npc_facing_[actor] = walker.walk.yaw_deg;
        if (ground.stuck) {
            send_npc_movement_with_watchers(*cs, walker.client_key, *npc, walker.walk.yaw_deg, 0, 0, walker.how);
            const auto summary = fmt::format(
                "{} was stopped by {} after {:.1f} m, at ({:.1f}, {:.1f}, {:.1f}) m.", npc->id,
                aoc::world::ground_stop_words(ground.stop, ground.mesh, structures()),
                std::hypot(npc->x - walker.from_x, npc->y - walker.from_y) / 100.0,
                npc->x / 100.0, npc->y / 100.0, npc->z / 100.0);
            spdlog::info("[Movement] {} ({})", summary, describe_move(walker.how));
            send_chat_line(*cs, cs->addr, walker.client_key, summary);
            it = npc_walkers_.erase(it);
            continue;
        }
        if (step.send) {
            if (send_npc_movement_with_watchers(*cs, walker.client_key, *npc, walker.walk.yaw_deg, step.vx, step.vy,
                                                walker.how))
                ++walker.sent;
            else
                ++walker.failed;
        }
        if (!step.stopped) { ++it; continue; }
        const double walked = std::hypot(npc->x - walker.from_x, npc->y - walker.from_y);
        const auto summary = fmt::format(
            "{} walked {:.1f} m to ({:.1f}, {:.1f}, {:.1f}) m: {} updates sent{}, the last at rest.",
            npc->id, walked / 100.0, npc->x / 100.0, npc->y / 100.0, npc->z / 100.0, walker.sent,
            walker.failed ? fmt::format(", {} could not be", walker.failed) : std::string{});
        spdlog::info("[Movement] {} ({})", summary, describe_move(walker.how));
        send_chat_line(*cs, cs->addr, walker.client_key, summary);
        it = npc_walkers_.erase(it);
    }
}


/// How much of its speed one of the fight's walks may go at this tick: the
/// share a snare leaves it (`world::movement_scale`, world/crowd_control.h)
/// times the creature's own `MoveSpeedMult`, nothing at all under a lock --
/// which is what the caller holds it where it stands by -- and what is
/// said of a change in either share, once, on the walker.
///
/// None under a stun, a knockdown, or a standing effect whose own
/// crowd-control record carries `DisableMovement` (`locks_movement` -- a
/// sleep like `Ranger_SleepTrap_Sleep` carries no tag at all, only that
/// record; a root over a snare still stops it dead). Under a snare it goes
/// on at the share of its speed the snare leaves, `1 - SnareValue` -- the
/// same SnareValue its stats component sends every client
/// (`standing_crowd_control`) -- and a walk home spends its time at that
/// share too (world/npc_walk.h, `speed_scale`). A snare that leaves
/// nothing holds it the way a lock does. A boss runs at its whole speed
/// through all of it: retail's server-side rebuild of the state both are
/// read from skips an actor tagged `Boss` (`world::ignores_crowd_control`,
/// world/monster_definition.h).
///
/// Beside that, whatever effects hold `MoveSpeedMult` down --
/// `Tank_AncestralBolas_Snare` (-0.3, a real end at 2 s) is the one that
/// lands on a creature in play; `world/move_speed_mult.h`'s own file
/// comment has the rest. An effect with no end at all --
/// `Mage_MagmaField_Slow`, `Anchored` -- is left out of the sum and named
/// once instead of freezing a creature for life
/// (`move_speed_mult_without_end`, the `MoveSpeedMult` twin of
/// `lock_without_end`, net/game_server/npc_attacks.inl). GetMaxSpeed
/// multiplies the client's own cache of that stat into a character's base
/// speed the same unconditional way it multiplies the snare's factor in
/// (client_routine.txt), so this folds the two into the same product
/// (`combined_run_speed_scale`) -- a boss included, since nothing in
/// retail's boss exemption touches the ordinary stat-modifier accumulator
/// (world/move_speed_mult.h's own file comment).
float GameServer::fight_walk_scale(NpcWalker& walker, const aoc::world::NpcCombatant& npc,
                       std::chrono::steady_clock::time_point now) {
    if (!walker.move_speed_base) walker.move_speed_base = move_speed_mult_base(npc);
    const float move_speed_mult_own_base = *walker.move_speed_base;
    float crowd_control_scale = 1.0f;
    float move_speed_scale = 1.0f;
    if (npc.status.effects.empty()) {
        ensure_stat_design();
        move_speed_scale = npc_walk_speed_.evaluate_without_effects(stat_design_.get(), move_speed_mult_own_base);
    } else {
        for (const auto& on : npc.status.effects)
            if (aoc::world::move_speed_mult_without_end(on) && endless_move_speed_mults_.insert(on.name).second)
                spdlog::warn("[Movement] {} stands on {} with no end -- its duration did not evaluate,"
                             " or was not positive -- so it never comes off MoveSpeedMult", on.name, npc.id);
        crowd_control_scale = aoc::world::ignores_crowd_control(npc.monster_definition)
            ? 1.0f
            : aoc::world::movement_scale(npc.status.effects, now, effect_records(), crowd_control_records());
        const auto [move_speed_low, move_speed_high] = move_speed_mult_bounds();
        move_speed_scale = aoc::world::move_speed_mult_scale(
            move_speed_mult_own_base, aoc::world::move_speed_mult_delta(npc.status.effects, now),
            move_speed_low, move_speed_high);
    }
    const float scale = aoc::world::combined_run_speed_scale(crowd_control_scale, move_speed_scale);
    if (!(scale > 0)) return scale;
    // Each logged on its own change, the way the snare's share always has
    // been, so one changing does not spam a tick where only the other
    // did, and neither claims the other's cause.
    if (crowd_control_scale != walker.crowd_control_scale)
        spdlog::info("[Movement] {} {}", npc.id,
                     crowd_control_scale < 1
                         ? fmt::format("is snared: {:.0f}% of its speed", crowd_control_scale * 100.0f)
                         : std::string("is no longer snared"));
    walker.crowd_control_scale = crowd_control_scale;
    // Unset on a brand-new walker (`NpcWalker::move_speed_scale`): the
    // creature's own untouched base is not always 1 (an elite's is
    // higher), so the first tick records it as the baseline rather than
    // comparing against a guess and announcing a "change" nothing made.
    if (walker.move_speed_scale && *walker.move_speed_scale != move_speed_scale)
        spdlog::info("[Movement] {} {}", npc.id,
                     move_speed_scale < move_speed_mult_own_base
                         ? fmt::format("MoveSpeedMult holds it to {:.0f}% of its speed",
                                       move_speed_scale * 100.0f)
                         : std::string("MoveSpeedMult no longer holds its speed down"));
    walker.move_speed_scale = move_speed_scale;
    return scale;
}


/// A walker for a walk the fight starts, from where `npc` stands toward
/// (`x_cm`, `y_cm`) at `speed_cm_s` for at most `seconds`, stopping
/// `stop_short_cm` short of it: sloping, so its height closes on `goal_z_cm`
/// in step with the ground it covers (`settle_height`), turned to face
/// where it is going, and clocked from now. The one place a chase, a
/// lunge, a walk home and a leash walk are started; the caller says which
/// of them it is, and puts the walker in `npc_walkers_`.
GameServer::NpcWalker GameServer::start_walker(const aoc::world::NpcCombatant& npc, double x_cm, double y_cm, double goal_z_cm,
                       double speed_cm_s, double seconds, double stop_short_cm) {
    NpcWalker walker;
    walker.walk = aoc::world::start_walk(npc.x, npc.y, npc.z, x_cm, y_cm, speed_cm_s, seconds,
                                         stop_short_cm, npc_facing(npc));
    walker.walk.slope = true;
    aoc::world::aim_walk(walker.walk, x_cm, y_cm, goal_z_cm);
    walker.final_stop_short_cm = walker.walk.stop_short_cm;
    walker.last_step = std::chrono::steady_clock::now();
    return walker;
}


/// A walk to a fixed place that is never aimed again -- how a creature
/// goes home (`walk_home`) and how it leashes (`walk_to_leash_point`) --
/// for as long as the way takes and a second: a creature of 200 cm/s that
/// a long chase took away needs more than the 30 s a chase runs between
/// aims. `kind` is the walker flag that says which walk it is, `said` what
/// the log calls it, and `stop_yaw_deg` the way it stands once it has
/// stopped, when that is not the way it walked (`NpcWalk::stop_yaw_deg`).
/// A creature that cannot run (speed 0) has a walk that stops on its
/// first step, where it stands.
///
/// `via`, when not empty, is the way there (`way_back`, npc_navmesh.inl):
/// the navmesh's corners, or the creature's own footsteps back, newest
/// first (`aoc::world::NpcFootsteps::way_back`), walked leg by leg before
/// the place itself (docs/creature-ai.md, "The way back"). Its time is the
/// whole route's length.
void GameServer::walk_to_place(const aoc::world::NpcCombatant& npc, double x_cm, double y_cm, double z_cm,
                   double speed_cm_s, double stop_short_cm, bool NpcWalker::*kind, const char* said,
                   std::optional<double> stop_yaw_deg,
                   const std::vector<aoc::world::WalkPoint>& via) {
    std::vector<aoc::world::WalkPoint> way(via.begin(), via.end());
    way.push_back({x_cm, y_cm, z_cm});
    const double distance = aoc::world::walk_route_length_cm(npc.x, npc.y, way);
    std::deque<aoc::world::WalkPoint> route(way.begin(), way.end());
    const double seconds = speed_cm_s > 0 ? std::max(kChaseSeconds, distance / speed_cm_s + 1.0) : kChaseSeconds;
    const auto first = route.front();
    route.pop_front();
    auto walker = start_walker(npc, first.x, first.y, first.z, speed_cm_s, seconds,
                               route.empty() ? stop_short_cm : 0.0);
    walker.*kind = true;
    walker.walk.stop_yaw_deg = stop_yaw_deg;
    walker.path = std::move(route);
    walker.final_stop_short_cm = std::max(0.0, stop_short_cm);
    if (via.empty())
        spdlog::info("[Movement] {} {}, {:.1f} m at {:.0f} cm/s", npc.id, said, distance / 100.0, speed_cm_s);
    else
        spdlog::info("[Movement] {} {}, {:.1f} m at {:.0f} cm/s along {} points of its way back", npc.id, said,
                     distance / 100.0, speed_cm_s, via.size());
    npc_walkers_.insert_or_assign(npc.actor_guid, std::move(walker));
}


/// The way back to a place along the creature's own footsteps, when
/// `leash_walk.along_footsteps` is on and it has any; nothing otherwise
/// (`walk_to_place`'s `via`). The footsteps it stands on are left out.
/// Spent once asked: a walk home that a new chase interrupts starts that
/// chase's footsteps afresh, so a later way back never retraces an older
/// fight's.
std::vector<aoc::world::WalkPoint> GameServer::footsteps_back(const aoc::world::NpcCombatant& npc) {
    const auto it = npc_footsteps_.find(npc.actor_guid);
    if (it == npc_footsteps_.end()) return {};
    std::vector<aoc::world::WalkPoint> way;
    if (creature_ai().leash_walk.along_footsteps && !it->second.empty()) {
        way = it->second.way_back({}, npc.x, npc.y, creature_ai().leash_walk.footstep_spacing_cm);
        way.pop_back();   // the place itself, which `walk_to_place` adds
    }
    npc_footsteps_.erase(it);
    return way;
}


/// How far from the target's centre, on its own floor, a chase stops.
double GameServer::chase_stop_cm(const ChaseStop& stop) {
    return stop.arrival_edge_cm ? aoc::world::arrival_stop(*stop.arrival_edge_cm, stop.radii_cm, 0).stop_cm
                                : stop.reach_cm * kChaseIntoReach;
}

/// The words the chase line says it stops at.
std::string GameServer::describe_chase_stop(const ChaseStop& stop) {
    if (stop.arrival_edge_cm)
        return fmt::format("it stops {:.0f} cm edge to edge ({:.0f} cm centre)", *stop.arrival_edge_cm,
                           chase_stop_cm(stop));
    return fmt::format("its reach {:.0f} cm", stop.reach_cm);
}

/// Where a creature its StateTree plan fights stops its chase, and how
/// fast it runs: its tree's own ArrivalDistance edge to edge
/// (`chase.tree_arrival`) at its tree's speed (`chase.tree_speed`), or the
/// legacy stop, 0.8 of the plan's reach from the centre -- the same stop
/// for its chase between swings (`fight_with_plan`) and through a swing
/// that walks on (npc_attacks.inl).
GameServer::ChaseStop GameServer::plan_chase_stop(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatPlan& plan,
                                                  bool target_is_npc) const {
    const auto& ai = creature_ai();
    const double radii = npc_body_radius(npc) + aoc::world::kPlayerCapsuleRadiusCm;
    ChaseStop stop;
    stop.radii_cm = radii;
    // The chase of the phase it fights in (W39): the Cyclops shaman's enrage closes to 280 cm, not 100.
    const auto* fight = plan.phases.empty() ? nullptr : npc_aggro_.find(npc.actor_guid);
    stop.reach_cm = aoc::abilities::plan_reach_edge_cm(plan, fight) + radii;
    if (ai.chase.tree_arrival) stop.arrival_edge_cm = aoc::abilities::chase_arrival_edge_cm(plan, fight);
    if (const auto* chase = aoc::abilities::phase_chase(plan, fight); ai.chase.tree_speed && chase)
        stop.speed_multiplier = chase->speed_multiplier;
    // Guard-vs-NPC chases stay at MaxRunSpeed (600 cm/s, Feb 7 capture); guard-vs-player
    // chases keep the tree's 3.0x speed (1800 cm/s, Feb 5 capture), while walking home
    // uses the tree's leash walk speed (1.0x = 600 cm/s).
    if (target_is_npc && ai.guards.enabled && ai.guards.chase_run_speed && npc.monster_definition &&
        npc_combat_scope_known(npc))
        stop.speed_multiplier = std::min(stop.speed_multiplier, 1.0);
    return stop;
}

/// A new chase walker keeps pace with a target drawing away at its stop
/// rather than arriving and running again (`chase.follow`,
/// world/npc_walk.h `NpcWalk::follow`; review of hotfix 2, finding 2).
void GameServer::follow_target(NpcWalker& walker) const {
    walker.walk.follow = creature_ai().chase.follow;
    walker.walk.settle_s = std::max(0.0, creature_ai().chase.follow_settle_s);
}

/// Whether the ground lets a chase on to its target: not while its walker
/// is stuck against something, or has stalled sliding back and forth in a
/// corner (`ground_walker_step`, `collision.stuck_unreachable`). That is
/// retail's NavAbuse check -- a target its pathing cannot reach -- whose
/// clock leashes the creature after `evade.unreachable_seconds`
/// (docs/creature-ai.md, "Leash and reset").
bool GameServer::ground_reachable(const NpcWalker& walker) const {
    return !(creature_ai().collision.stuck_unreachable && walker.ground_blocked());
}

GameServer::ChaseOutcome GameServer::chase(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, const ChaseStop& stop) {
    if (aoc::world::is_npc_key(who.key)) {
        // A creature it fights (docs/creature-ai.md, "Guards"): chased
        // while anybody watches the one chasing, straight -- it leaves
        // no trail.
        if (!npc_watched(npc)) return {};
    } else {
        // Pet and mount hate keys keep their own target and position; only
        // connection visibility is checked through the owner's connection.
        auto* cs = hate_client(who.key);
        if (cs && !cs->chased) {
            stop_chase(npc);
            return {true, false, true};
        }
        // An unwatched target cannot be chased; report unreachable so the evade clock runs and leashes via NavAbuse
        // rather than holding the player in combat indefinitely.
        if (!cs || !watching(*cs, npc)) return {false, true, false};
    }
    // An ambient walk gives way to the chase at once: the walker below, and `grounded_chase`'s, return nothing while another
    // walk runs.
    ambient_walk_.yield(npc.actor_guid);
    // Round what stands in the way wherever the navmesh covers both ends
    // (`nav_chase_plan`, npc_navmesh.inl); elsewhere the chase it had.
    if (auto nav = nav_chase_plan(npc, who, stop)) return grounded_chase(npc, who, stop, std::move(nav));
    if (creature_ai().grounding.enabled) return grounded_chase(npc, who, stop);
    const double goal_z = aoc::world::chase_goal_z_cm(who.z_cm, visible_landscape(who.x_cm, who.y_cm),
        aoc::world::standing_height_of(npc.monster_definition));
    const auto it = npc_walkers_.find(npc.actor_guid);
    if (it != npc_walkers_.end() && it->second.chase) {
        // A parked chase walks again once they are
        // `chase.resume_beyond_cm` past its stop (`aim_walk`); until
        // then it stands, turned to face them. One the ground holds
        // (`ground_reachable`) has no way to them. Preserve facing while a
        // rotation-locking effect stands so a subsequent stop cannot turn it.
        const bool rotation_locked = npc_rotation_locked(
            npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records());
        const double kept_yaw = rotation_locked ? npc_facing(npc) : it->second.walk.yaw_deg;
        aoc::world::aim_walk(it->second.walk, who.x_cm, who.y_cm, goal_z);
        if (rotation_locked) it->second.walk.yaw_deg = kept_yaw;
        it->second.walk.seconds_left = kChaseSeconds;
        return {ground_reachable(it->second), it->second.walk.parked || it->second.ground_stuck, false};
    }
    // A walk home, or a step back from somebody who has since stepped out
    // of reach, turns into the chase; a GM's own `!walk` is left to finish.
    if (it != npc_walkers_.end() && !it->second.home && !it->second.back) return {};
    // A creature that cannot run -- the Cyclops shaman's totem, 0 -- stays
    // where it stands, rather than starting a walk every tick that ends
    // at once on an update at rest.
    const double speed = run_speed(npc) * std::max(0.0, stop.speed_multiplier);
    if (!(speed > 0)) return {};
    auto walker = start_walker(npc, who.x_cm, who.y_cm, goal_z, speed, kChaseSeconds, chase_stop_cm(stop));
    if (npc_rotation_locked(npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records()))
        walker.walk.yaw_deg = npc_facing(npc);
    walker.chase = true;
    follow_target(walker);
    spdlog::info("[Movement] {} chases {} from ({:.0f}, {:.0f}): {:.1f} m away, {}", npc.id, who.key, npc.x,
                 npc.y, std::hypot(who.x_cm - npc.x, who.y_cm - npc.y) / 100.0, describe_chase_stop(stop));
    npc_walkers_.insert_or_assign(npc.actor_guid, std::move(walker));
    return {};
}


/// Whether both ends of a chase stand on the landscape's own heights,
/// which then settle every step's height (`settle_height`): the creature
/// on the landscape where it stands, and the target's floor the ground
/// itself (`contender_floor`'s first case). The planner makes no
/// vertical test then.
bool GameServer::landscape_between(const aoc::world::NpcCombatant& npc, double standing_cm,
                       const aoc::world::Contender& who) {
    const auto ours = visible_landscape(npc.x, npc.y);
    if (!ours || !who.floor_cm || !who.floor_grounded) return false;
    if (!aoc::world::on_landscape(npc.z, ours, standing_cm)) return false;
    const auto theirs = visible_landscape(who.x_cm, who.y_cm);
    return theirs && std::abs(*theirs - *who.floor_cm) < 1.0;
}


/// The chase planned on known ground (world/npc_ground_chase.h): its
/// route becomes the walk's goal and the rest of its path, re-aimed every
/// tick; a plan that goes nowhere stands it where it is. `nav`, when the
/// navmesh planned the way (`nav_chase_plan`), is that plan instead.
GameServer::ChaseOutcome GameServer::grounded_chase(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                            const ChaseStop& stop, std::optional<aoc::world::ChasePlan> nav) {
    const auto& ai = creature_ai();
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    aoc::world::ChaseSelf self;
    self.x = npc.x;
    self.y = npc.y;
    self.z = npc.z;
    self.standing_cm = standing;
    self.reach_cm = stop.reach_cm;
    self.arrival_edge_cm = stop.arrival_edge_cm;
    self.radii_cm = stop.radii_cm;
    self.floor_slack_up_cm = placement_slack_cm(npc, standing);
    aoc::world::ChaseTarget target;
    target.key = who.key;
    target.x = who.x_cm;
    target.y = who.y_cm;
    target.z = who.z_cm;
    if (who.floor_grounded) target.floor_cm = who.floor_cm;
    target.mounted = who.mounted;
    target.trail = who.trail;
    auto& cursor = npc_chase_cursors_[npc.actor_guid];
    auto plan = nav ? std::move(*nav)
                    : aoc::world::plan_chase(self, target, cursor, ai.chase_rule(),
                                             landscape_between(npc, standing, who));
    if (!nav) detour_walk_around_walls(npc, plan.route);
    say_chase_way(npc, who, plan, cursor);
    const bool reachable = plan.reachable();
    // Nowhere to go, or already as close as the plan goes: it stands --
    // parked, a chase walker kept, with `chase.park_at_arrival`
    // (`park_chase`).
    if (plan.route.empty()) {
        park_chase(npc);
        return {reachable, true, false};
    }
    if (ai.chase.separation) separate_chase_stop(npc, who, plan);
    const auto& goal = plan.route.front();
    const auto it = npc_walkers_.find(npc.actor_guid);
    // A walker following its target (`NpcWalk::follow`) settles at its
    // stop on its own -- it stops once the target has held still -- so a
    // tick on which the target barely moved does not park it here with a
    // stop of its own (review of hotfix 2, finding 2).
    const bool following = it != npc_walkers_.end() && it->second.chase && it->second.walk.follow &&
                           !it->second.walk.parked;
    if (plan.route.size() == 1 && std::hypot(goal.x - npc.x, goal.y - npc.y) <= plan.stop_short_cm + 1.0 &&
        !following) {
        park_chase(npc);
        return {reachable, true, false};
    }
    std::deque<aoc::world::WalkPoint> rest(plan.route.begin() + 1, plan.route.end());
    if (it != npc_walkers_.end() && it->second.chase) {
        auto& walker = it->second;
        walker.path = std::move(rest);
        walker.final_stop_short_cm = plan.stop_short_cm;
        walker.ends_at_target = plan.ends_at_target;
        walker.walk.stop_short_cm = walker.path.empty() ? plan.stop_short_cm : 0.0;
        // A parked chase whose route has legs beyond its first has
        // somewhere to go however near that first point is; one aimed
        // straight at them walks again only once they are
        // `chase.resume_beyond_cm` past its stop (`aim_walk`).
        if (walker.walk.parked && !walker.path.empty()) aoc::world::unpark_walk(walker.walk);
        const bool rotation_locked = npc_rotation_locked(
            npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records());
        const double kept_yaw = rotation_locked ? npc_facing(npc) : walker.walk.yaw_deg;
        aoc::world::aim_walk(walker.walk, goal.x, goal.y, goal.z);
        if (rotation_locked) walker.walk.yaw_deg = kept_yaw;
        walker.walk.seconds_left = kChaseSeconds;
        // Parked, or held where it stands by the ground, it stands where
        // it is: turn it to face them. Held by the ground, it has no way
        // to them whatever the plan says (`ground_reachable`).
        return {reachable && ground_reachable(walker), walker.walk.parked || walker.ground_stuck, false};
    }
    // A walk home, or a step back from somebody who has since stepped out
    // of reach, turns into the chase; a GM's own `!walk`, a lunge and a
    // leash walk are left to finish.
    if (it != npc_walkers_.end() && !it->second.home && !it->second.back) return {reachable, false, false};
    const double speed = run_speed(npc) * std::max(0.0, stop.speed_multiplier);
    if (!(speed > 0)) return {reachable, true, false};
    auto walker = start_walker(npc, goal.x, goal.y, goal.z, speed, kChaseSeconds,
                               rest.empty() ? plan.stop_short_cm : 0.0);
    if (npc_rotation_locked(npc, std::chrono::steady_clock::now(), effect_records(), crowd_control_records()))
        walker.walk.yaw_deg = npc_facing(npc);
    walker.chase = true;
    follow_target(walker);
    walker.path = std::move(rest);
    walker.final_stop_short_cm = plan.stop_short_cm;
    walker.ends_at_target = plan.ends_at_target;
    const double gap = plan.target_floor_cm ? *plan.target_floor_cm - plan.own_floor_cm : 0.0;
    spdlog::info("[Movement] {} chases {} from ({:.0f}, {:.0f}, {:.0f}): {:.1f} m away, {:+.0f} cm floor to "
                 "floor, {}, {}, {:.0f} cm/s", npc.id, who.key, npc.x, npc.y, npc.z,
                 std::hypot(who.x_cm - npc.x, who.y_cm - npc.y) / 100.0, gap, describe_chase_stop(stop),
                 aoc::world::describe_way(plan.way), speed);
    npc_walkers_.insert_or_assign(npc.actor_guid, std::move(walker));
    return {reachable, false, false};
}


/// The chase's last leg, straight at its target and `plan.stop_short_cm`
/// short of it, ends instead at the spot `separated_chase_stop` turns its
/// stop to, clear of the other creatures fighting the same target -- where
/// their own walks end, or where they stand -- with no stop short of it.
/// A turned spot has to stand on the navmesh's floor within
/// `kChaseSeparationFloorCm` of the stop's own and see the target over
/// unbroken floor; anything else keeps the stop the plan had. A creature
/// already within its stop parks where it stands, as before.
void GameServer::separate_chase_stop(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                                     aoc::world::ChasePlan& plan) {
    auto& chasers = npc_chasers_[who.key];
    if (std::find(chasers.begin(), chasers.end(), npc.actor_guid) == chasers.end())
        chasers.push_back(npc.actor_guid);
    if (!(plan.reachable() && plan.ends_at_target && plan.route.size() == 1 && plan.stop_short_cm > 0)) return;
    auto& goal = plan.route.front();
    const double distance = std::hypot(npc.x - goal.x, npc.y - goal.y);
    if (!(distance > plan.stop_short_cm)) return;
    const double along = plan.stop_short_cm / distance;
    const aoc::world::ChaseSpot stop{goal.x + (npc.x - goal.x) * along, goal.y + (npc.y - goal.y) * along,
                                     npc_body_radius(npc)};
    std::vector<aoc::world::ChaseSpot> others;
    std::erase_if(chasers, [&](uint64_t actor) {
        if (actor == npc.actor_guid) return false;
        const auto* other = npc_combat().find(actor);
        const auto* fight = npc_aggro_.find(actor);
        if (!other || !other->alive() || !fight || fight->target != who.key) return true;
        aoc::world::ChaseSpot spot{other->x, other->y, npc_body_radius(*other)};
        // Still walking its last leg: where that walk ends.
        const auto walking = npc_walkers_.find(actor);
        if (walking != npc_walkers_.end() && walking->second.chase && walking->second.path.empty()) {
            const auto& walk = walking->second.walk;
            const double left = std::hypot(walk.x - walk.goal_x, walk.y - walk.goal_y);
            const double short_of = left > walk.stop_short_cm ? walk.stop_short_cm / left : 1.0;
            spot.x = walk.goal_x + (walk.x - walk.goal_x) * short_of;
            spot.y = walk.goal_y + (walk.y - walk.goal_y) * short_of;
        }
        others.push_back(spot);
        return false;
    });
    const auto turned = aoc::world::separated_chase_stop(goal.x, goal.y, stop, others);
    if (turned.x == stop.x && turned.y == stop.y) return;
    const auto& nav = nav_mesh();
    if (nav.empty()) return;
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    const auto agent = nav_agent_of(npc);
    const auto under = nav_floor_under(turned.x, turned.y, goal.z, standing, agent);
    if (!under || std::abs(*under - (goal.z - standing)) > kChaseSeparationFloorCm) return;
    const auto ray = nav.raycast({goal.x, goal.y, goal.z - standing}, {turned.x, turned.y, *under}, agent);
    if (!ray || ray->share < 0.999) return;
    goal = {turned.x, turned.y, *under + standing};
    plan.stop_short_cm = 0;
}


/// Why a chase goes nowhere, in words: for the line that says it stands,
/// and for the evade that follows (npc_attacks.inl, `evade`).
std::string GameServer::chase_block_reason(const aoc::world::ChasePlan& plan, const aoc::world::Contender& who) {
    const double gap = plan.target_floor_cm ? *plan.target_floor_cm - plan.own_floor_cm : 0.0;
    switch (plan.block) {
    case aoc::world::ChaseBlock::Above:
        return fmt::format("their floor is {:.0f} cm above its own and nobody walked a way up", gap);
    case aoc::world::ChaseBlock::Below:
        return fmt::format("their floor is {:.0f} cm below its own and nobody walked a way down", -gap);
    case aoc::world::ChaseBlock::Airborne: {
        const auto* cs = clients_.find(who.key);
        if (cs && cs->ground_trail.airborne())
            return fmt::format("they are in the air ({:.1f} s)",
                               steady_seconds(std::chrono::steady_clock::now()) -
                                   cs->ground_trail.airborne_since());
        return "they moved some way that never touched the ground";
    }
    case aoc::world::ChaseBlock::Mounted:
        return fmt::format("they ride {:.0f} cm {} its floor", std::abs(gap), gap >= 0 ? "above" : "below");
    case aoc::world::ChaseBlock::NoWalkedWay:
        return fmt::format("no ground they walked joins its own within {:.0f} m",
                           creature_ai().trail_chase.blind_hop_cm / 100.0);
    case aoc::world::ChaseBlock::NoNavWay:
        return "the navmesh has no way to them";
    case aoc::world::ChaseBlock::None: break;
    }
    return "nothing stops it";
}


/// What a chase is doing, said once each time it changes: whether it
/// can reach them at all, and if not why, at once; a change between two
/// ways that both reach them at most once a second, so a creature
/// crossing `direct_cm` back and forth does not fill the log.
void GameServer::say_chase_way(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                   const aoc::world::ChasePlan& plan, aoc::world::ChaseCursor& cursor) {
    using aoc::world::ChaseWay;
    if (cursor.logged && cursor.logged_way == plan.way && cursor.logged_block == plan.block) return;
    const double now_s = steady_seconds(std::chrono::steady_clock::now());
    const bool was_reachable = cursor.logged_way == ChaseWay::Straight || cursor.logged_way == ChaseWay::Trail ||
                               cursor.logged_way == ChaseWay::JoinTrail || cursor.logged_way == ChaseWay::Ride ||
                               cursor.logged_way == ChaseWay::Navmesh;
    const bool urgent = !cursor.logged || was_reachable != plan.reachable() || cursor.logged_block != plan.block;
    if (!urgent && now_s - cursor.logged_at_s < 1.0) return;
    cursor.logged = true;
    cursor.logged_way = plan.way;
    cursor.logged_block = plan.block;
    cursor.logged_at_s = now_s;
    switch (plan.way) {
    case ChaseWay::Straight:
        spdlog::info("[Movement] {} goes straight at {}", npc.id, who.key);
        return;
    case ChaseWay::Trail:
    case ChaseWay::JoinTrail:
        spdlog::info("[Movement] {} follows {}'s trail: {} walked points ahead", npc.id, who.key,
                     plan.trail_points_ahead);
        return;
    case ChaseWay::Ride:
        spdlog::info("[Movement] {} goes after {}'s mount on its own floor", npc.id, who.key);
        return;
    case ChaseWay::PartialTrail:
        spdlog::info("[Movement] {} cannot reach {}: {} (it walks to where their walked ground ends)", npc.id,
                     who.key, chase_block_reason(plan, who));
        return;
    case ChaseWay::Approach:
        spdlog::info("[Movement] {} cannot reach {}: {} (it goes as close as it can)", npc.id, who.key,
                     chase_block_reason(plan, who));
        return;
    case ChaseWay::Stand:
        spdlog::info("[Movement] {} cannot reach {}: {} (it stands)", npc.id, who.key,
                     chase_block_reason(plan, who));
        return;
    case ChaseWay::Navmesh:
        spdlog::info("[Movement] {} goes by the navmesh to {}: {} corners ahead", npc.id, who.key,
                     plan.route.size());
        return;
    }
}


/// The last plan's reason, for the evade's own line: the cursor keeps
/// what was said, and the gap is asked again here.
std::string GameServer::last_chase_reason(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who) {
    const auto it = npc_chase_cursors_.find(npc.actor_guid);
    if (it == npc_chase_cursors_.end() || !it->second.logged) return "no way to them";
    aoc::world::ChasePlan plan;
    plan.way = it->second.logged_way;
    plan.block = it->second.logged_block;
    plan.own_floor_cm = npc.z - aoc::world::standing_height_of(npc.monster_definition);
    if (who.floor_cm) plan.target_floor_cm = who.mounted ? who.z_cm - aoc::world::kPlayerStandingHeightCm
                                                         : *who.floor_cm;
    return chase_block_reason(plan, who);
}


/// One tick of a swing's own `AoCAnimNotifyState_VelocityToLocation`
/// window (docs/creature-lunges.md): starts a `lunge`-kind walker the
/// first tick the window is open and re-aims it at the struck target's
/// own live position every tick after, the way `chase` re-aims an
/// existing chase walker -- a walker in flight that another window started
/// is ended instead, and this window starts its own (`lunge_in_flight`,
/// world/npc_lunge.h). Its goal height is a chase's own
/// (`chase_goal_z_cm`, `standing_height_of`): the landscape's own ground
/// under the target plus the creature's own standing height, never the
/// target's own reported z. Speed is the window's own, or --
/// `constant_time` -- the remaining 3D distance over what is left of the
/// window, recomputed every tick (`aim_lunge`, world/npc_lunge.h); a
/// creature's own montage plays at rate one (npc_attacks.inl,
/// `begin_swing`'s own comment), so there is no play rate left to fold
/// in. Facing follows the window's own `force_look_at`. Stops
/// `lunge_stop_short_cm` short: the two capsules' own radii, touching
/// rather than overlapping -- the creature's own `body_radius_cm`
/// (world/monster_definition.h) plus the target's,
/// `kDefaultNpcBodyRadiusCm` (world/npc.h), the one number a player's own
/// capsule is known by (abilities/combat_settings.h) -- never `ArrivedDist`
/// (docs/creature-lunges.md, "How fast, and where it stops").
///
/// A movement lock holds it where it stands, the same test a chase is
/// refused by (`aoc::world::locks_movement`; a boss ignores it, same as
/// any other lock) -- stopped here, before this kind is ever created or
/// continued, rather than inside `tick_npc_movement`'s own step, which
/// never scales a lunge's speed at all (docs/creature-lunges.md, "No
/// slow-down"). Under `client_mu_`, from the combat tick.
void GameServer::lunge(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
          const aoc::world::NpcLunge& window) {
    // `!mob ... stationary` fights where it stands (`run_speed` is 0): no lunge either, since nothing would walk it home again.
    if (npc.behaviour == aoc::world::MobBehaviour::Stationary) return;
    ambient_walk_.yield(npc.actor_guid);   // the lunge below leaves any other walk to finish
    const auto now = std::chrono::steady_clock::now();
    const bool locked = !aoc::world::ignores_crowd_control(npc.monster_definition) &&
        aoc::world::locks_movement(npc.status, now, effect_records(), crowd_control_records());
    if (locked) { stop_chase(npc); return; }
    // With `grounding` on, the target's own floor when it is grounded and
    // a blind hop could step to it, else the height it has
    // (`aoc::world::grounded_hop_z_cm`; docs/creature-ai.md).
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    double goal_z = 0;
    if (creature_ai().grounding.enabled) {
        aoc::world::ChaseSelf self;
        self.x = npc.x;
        self.y = npc.y;
        self.z = npc.z;
        self.standing_cm = standing;
        self.floor_slack_up_cm = placement_slack_cm(npc, standing);
        aoc::world::ChaseTarget target;
        target.key = who.key;
        target.x = who.x_cm;
        target.y = who.y_cm;
        target.z = who.z_cm;
        if (who.floor_grounded) target.floor_cm = who.floor_cm;
        target.mounted = who.mounted;
        goal_z = aoc::world::grounded_hop_z_cm(self, target, creature_ai().chase_rule(),
                                               landscape_between(npc, standing, who));
    } else {
        goal_z = aoc::world::chase_goal_z_cm(who.z_cm, visible_landscape(who.x_cm, who.y_cm), standing);
    }
    const aoc::world::LungeRule rule{window.speed_cm_s, window.constant_time, window.force_look_at};
    const double remaining = std::chrono::duration<double>(window.ends_at - now).count();
    auto it = npc_walkers_.find(npc.actor_guid);
    if (it != npc_walkers_.end() && it->second.lunge) {
        // The window's own walker, a tick on, is re-aimed. Another window's -- an earlier one that ended with a few
        // milliseconds of its walker's time left -- cannot serve this one: `aim_lunge` leaves its stop and its time as the
        // earlier window set them, and when it ran out of time under this window it reported this window's `lunge_ends_at`
        // as used (`lunge_arrived`), so a leap that followed a run-up never started (`aoc::world::lunge_in_flight`, #1876).
        // It is ended as every lunge walker is where a window finds its creature locked (`stop_chase`: the watchers are
        // told it stands, it is no longer moving, it goes), and the window below starts its own, or leaves the creature
        // standing when its stop says it need not move. Its window is gone from the fight's list already (`lunge_now`
        // drops a window whose end has passed), so there is no `lunge_arrived` to say.
        if (aoc::world::lunge_in_flight(it->second.lunge_ends_at, window.ends_at) == aoc::world::LungeInFlight::ReAim) {
            aoc::world::aim_lunge(it->second.walk, rule, who.x_cm, who.y_cm, goal_z, remaining);
            it->second.lunge_ends_at = window.ends_at;
            return;
        }
        stop_chase(npc);
        it = npc_walkers_.end();
    }
    // A GM's own !walk is left to finish; a step back gives way to the
    // swing's own lunge (`step_back`), and so does a chase -- parked, or
    // walking on through a swing whose tree does not stop it
    // (`attacks.stop_per_ability`), where a swing used to have stopped
    // it before any lunge window opened.
    if (it != npc_walkers_.end() &&
        !aoc::abilities::NpcSwingMotionPolicy::can_lunge_override_walker(
            it->second.back, it->second.chase, it->second.ambient, it->second.home))
        return;
    // Where it stops: the capsules touching, or the point itself, or -- a window whose row says `stop_short_cm` -- that many
    // cm short of its target, centre to centre, with a creature already within it left where it stands: no walker, no step
    // back (`aoc::world::lunge_window_stop`, docs/creature-lunges.md, "A window's own stop"). This server's stand-in for
    // retail's held Loop and its Release gate, not a notify field.
    const double to_target = std::hypot(who.x_cm - npc.x, who.y_cm - npc.y);
    const auto stop = aoc::world::lunge_window_stop(npc.body_radius_cm, aoc::world::kDefaultNpcBodyRadiusCm, window.fixed,
                                                    window.stop_at_point, window.stop_short_cm, to_target);
    if (!stop.moves) return;
    auto walker = start_walker(npc, who.x_cm, who.y_cm, goal_z, rule.speed_cm_s, remaining, stop.stop_short_cm);
    // `start_walk` already turned to face the target through its own
    // `aim_walk` call; undone here so `aim_lunge`'s own "keep the yaw it
    // had" has the creature's real facing to keep when `force_look_at`
    // is not set.
    walker.walk.yaw_deg = npc_facing(npc);
    aoc::world::aim_lunge(walker.walk, rule, who.x_cm, who.y_cm, goal_z, remaining);
    walker.lunge = true;
    walker.lunge_falling = window.falling_mode;
    walker.lunge_ends_at = window.ends_at;
    spdlog::info("[Movement] {} lunges at {} from ({:.0f}, {:.0f}): {:.0f} cm/s, stopping {:.0f} cm short",
                 npc.id, who.key, npc.x, npc.y, walker.walk.speed_cm_s, stop.stop_short_cm);
    npc_walkers_.insert_or_assign(npc.actor_guid, std::move(walker));
}


/// One update for a creature, at where the server now has it, to every
/// connection that has it open, each on its own channel for it. `how` is
/// the fight's own per-step shape (unreliable, `fight_update(false)`) for
/// a moving update; its callers pass `fight_update(true)` instead for an
/// at-rest update. It has no default argument: one built from `NpcMoveOptions`'s
/// member initializers is refused inside the class that nests it (GCC,
/// "default member initializer ... required before the end of its
/// enclosing class"), which is also why GameServer's own default
/// constructor delegates. At rest it goes reliably since every
/// update now also carries `CurrentMovementInput` (handle 67, docs/
/// replicated-movement.md, "Handle 67 is half of `Moving`") and this
/// server sends 1 whenever it moves at all: a lost unreliable stop would
/// leave the client with the creature's last velocity *and*
/// CurrentMovementInput = 1, so the client would run it in place, a
/// worse glitch than the slide-with-idle-pose this branch used to leave.
/// A reliable stop that lands late, after a newer moving update, only
/// freezes the creature until the next update 62.5 ms later.
void GameServer::send_npc_movement_to_watchers(const aoc::world::NpcCombatant& npc, double yaw_deg, double vx, double vy,
                                   const NpcMoveOptions& how) {
    const auto population = population_radius_cm_ > 0 ? population_actors_.find(npc.actor_guid) : population_actors_.end();
    if (population == population_actors_.end()) {
        for (auto& [client_key, cs] : clients_)
            if (watching(cs, npc)) send_npc_movement(cs, client_key, npc, yaw_deg, vx, vy, how);
        return;
    }
    // A population creature stays open on a connection only while its placement is within the close radius of where
    // the player stands (tick_monster_population), so a connection standing well past that is not asked whether it
    // watches: `watching`'s lookup on every connection for every update was 5 % of the combat thread at 41 players
    // (perf on the live server, 2026-11-04). Half the close radius again of slack covers a close still owed and the
    // positions' age (`move_viewers`). A creature that chased somebody away from its placement is kept open for them
    // while it hates them (tick_monster_population, #1032), so where it stands now counts as well.
    const double beyond = population_radius_cm_ * aoc::world::MonsterPopulation::kCloseRadiusScale * 1.5;
    const struct { double x_cm, y_cm, z_cm; } now_at{npc.x, npc.y, npc.z};
    for (const auto& viewer : move_viewers()) {
        if (viewer.placed && !aoc::world::within_radius(population->second.placement, viewer.at, beyond) &&
            !aoc::world::within_radius(now_at, viewer.at, beyond))
            continue;
        if (watching(*viewer.cs, npc)) send_npc_movement(*viewer.cs, *viewer.key, npc, yaw_deg, vx, vy, how);
    }
}

const std::vector<GameServer::MoveViewer>& GameServer::move_viewers() {
    const auto now = std::chrono::steady_clock::now();
    if (now < move_viewers_due_ && clients_.erasures() == move_viewers_erasures_ && clients_.size() == move_viewers_size_)
        return move_viewers_;
    move_viewers_due_ = now + std::chrono::milliseconds(100);
    move_viewers_erasures_ = clients_.erasures();
    move_viewers_size_ = clients_.size();
    move_viewers_.clear();
    for (auto& [client_key, cs] : clients_)
        move_viewers_.push_back({&cs, &client_key, cs.position_current.value_or(std::array<double, 3>{}),
                                 cs.position_current.has_value()});
    return move_viewers_;
}


/// A chase that has closed to reach ends where the creature stands, with
/// the one update at rest every walk ends on, so it does not slide on
/// through the swing the tick starts next -- and so does a walk home that
/// somebody has come back into reach of, and a lunge whose target is gone
/// or whose window a movement lock has stopped (`lunge`, above).
///
/// A parked chase (`park_chase`) is let go without a word: its stop went
/// out when it parked, and the yaw it has faced since is `face_target`'s,
/// which a second stop at the walk's own yaw would turn back.
void GameServer::stop_chase(const aoc::world::NpcCombatant& npc) {
    const auto it = npc_walkers_.find(npc.actor_guid);
    if (it == npc_walkers_.end() ||
        !(it->second.chase || it->second.home || it->second.lunge || it->second.move_to))
        return;
    // A stop: reliable (see send_npc_movement_to_watchers).
    if (!it->second.walk.parked) {
        const double stop_yaw = npc_rotation_locked(npc, std::chrono::steady_clock::now(),
                                                    effect_records(), crowd_control_records())
            ? npc_facing(npc)
            : it->second.walk.yaw_deg;
        if (it->second.lunge_falling) {
            auto how = fight_update(true);
            how.replicated_mode = 10;  // MOVE_NavWalking (2) | 8
            send_npc_movement_to_watchers(npc, stop_yaw, 0, 0, how);
        } else {
            send_npc_movement_to_watchers(npc, stop_yaw, 0, 0, fight_update(true));
        }
    }
    set_npc_moving(npc.actor_guid, false);
    npc_walkers_.erase(it);
}


/// A chase that has come as close as its plan goes, or has nowhere to
/// go, stands where it is with its walker kept (`chase.park_at_arrival`;
/// hotfix 2 stage 3 M2): one stop, sent the first time, and nothing more
/// while it stays parked -- the next tick's chase re-aims the same walker
/// (`aim_walk`) instead of starting a new one with a stop of its own. The
/// planner's stand branches come here (`grounded_chase`); a walker that
/// is not a chase -- a walk home, a lunge -- is stopped as before
/// (`stop_chase`), and so is every walker with the switch off.
void GameServer::park_chase(const aoc::world::NpcCombatant& npc) {
    const auto it = npc_walkers_.find(npc.actor_guid);
    if (it == npc_walkers_.end()) return;
    auto& walker = it->second;
    if (!walker.chase || !creature_ai().chase.park_at_arrival) {
        stop_chase(npc);
        return;
    }
    if (walker.walk.parked) return;
    // A stop: reliable (see send_npc_movement_to_watchers).
    const double stop_yaw = npc_rotation_locked(npc, std::chrono::steady_clock::now(),
                                                effect_records(), crowd_control_records())
        ? npc_facing(npc)
        : walker.walk.yaw_deg;
    send_npc_movement_to_watchers(npc, stop_yaw, 0, 0, fight_update(true));
    walker.sent_move = {};   // the client has it at rest: the next moving update goes out (`move_thin`)
    set_npc_moving(npc.actor_guid, false);
    aoc::world::park_walk(walker.walk, creature_ai().chase.resume_beyond_cm);
}


/// Any of the fight's walks ended where the creature stands, a step back
/// (`step_back`) as well: what a fight that is over does to whatever
/// walk it left running. `stop_chase` leaves a step back alone, because
/// it is asked right before every swing and the step back goes on
/// through the swing (playtest).
void GameServer::stop_walk(const aoc::world::NpcCombatant& npc) {
    const auto it = npc_walkers_.find(npc.actor_guid);
    if (it == npc_walkers_.end() || !it->second.back) { stop_chase(npc); return; }
    const double stop_yaw = npc_rotation_locked(npc, std::chrono::steady_clock::now(),
                                                effect_records(), crowd_control_records())
        ? npc_facing(npc)
        : walker_facing(it->second);
    send_npc_movement_to_watchers(npc, stop_yaw, 0, 0, fight_update(true));
    set_npc_moving(npc.actor_guid, false);
    npc_walkers_.erase(it);
}


/// A creature at rest turns to face its target unless a standing effect
/// disables rotation. A movement-only root still permits turning: one
/// update at rest with the new yaw, when it has turned by at least one
/// step of the byte the client reads a yaw from, and no oftener than a
/// walk's own cadence. A creature's facing otherwise changes only
/// through a walk, so a rooted one kept whatever way it faced when the
/// root landed, and one a player circled in reach never turned. The
/// playtest brain's (ed23fcc0: "a rooted mob still turns to watch its
/// target"; its in-reach stand, a909bd12), put back on this engine at the
/// merges of develop, 2026-09-27 and 2026-10-01. A walk under way faces
/// its own way; a held one is turned, and its walk re-aims when the hold
/// ends; so is a parked chase (`park_chase`), which turns on the spot
/// until it runs again. At rest, so reliable
/// (`send_npc_movement_to_watchers`).
///
/// Not at once (`chase.turn_rate_deg_s`; aggro calibration C4,
/// world/npc_turn.h): by at most `rate_deg_s` a second for the time since
/// it was last asked, the short way -- retail's AoC Rotate To,
/// RotationSpeed x DeltaTime a tick (protocol-ref). `rate_deg_s` is the
/// chase's own when none is given, and 0 holds the facing (an option
/// whose state has no Rotate To). The facing keeps what a slow turn adds
/// below a step of the byte, and the client is sent it once the yaw it
/// was last sent is a step behind. `chase.turn_rate_deg_s` 0: at once,
/// the server before.
void GameServer::face_target(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                 std::chrono::steady_clock::time_point now, std::optional<double> rate_deg_s) {
    if (attached_characters_.is_planted_tree(npc.actor_guid) || !(run_speed(npc) > 0.0)) return;
    if (!aoc::world::ignores_crowd_control(npc.monster_definition)
        && aoc::world::locks_rotation(npc.status, now, effect_records(), crowd_control_records()))
        return;
    if (const auto it = npc_walkers_.find(npc.actor_guid);
        it != npc_walkers_.end() && !it->second.held && !it->second.walk.parked && !it->second.ground_stuck)
        return;
    const double dx = who.x_cm - npc.x, dy = who.y_cm - npc.y;
    if (std::hypot(dx, dy) < 1.0) return;
    double yaw = std::atan2(dy, dx) * 180.0 / 3.14159265358979323846;
    if (yaw < 0) yaw += 360.0;
    const double turn_rate = creature_ai().chase.turn_rate_deg_s;
    if (!(turn_rate > 0)) {
        if (std::abs(std::remainder(yaw - npc_facing(npc), 360.0)) < kFacingStepDeg) return;
        auto& turned_at = npc_turned_at_[npc.actor_guid];
        if (now - turned_at < std::chrono::duration<double>(aoc::world::NpcWalk::kUpdatePeriod)) return;
        turned_at = now;
        npc_facing_[npc.actor_guid] = yaw;
        send_npc_movement_to_watchers(npc, yaw, 0, 0, fight_update(true));
        return;
    }
    auto& turn = npc_turns_[npc.actor_guid];
    // The time since it was last asked: every tick it stands in a fight,
    // and no more than two updates' worth after a while it was not (a
    // walk, a creature just stopped), so it never turns at once.
    const double since = turn.asked.time_since_epoch().count()
        ? std::min(std::chrono::duration<double>(now - turn.asked).count(), kTurnGapS) : 0.0;
    turn.asked = now;
    const double before = npc_facing(npc);
    // Something else -- a walk, a stop, a lunge -- set its facing since it
    // last turned here: that is the yaw the client was sent.
    if (!turn.known || std::abs(std::remainder(before - turn.left, 360.0)) > 1e-9) turn.sent = before;
    const double rate = rate_deg_s.value_or(turn_rate);
    const double after = rate > 0 ? aoc::world::turn_toward(before, yaw, rate, since) : before;
    npc_facing_[npc.actor_guid] = after;
    turn.left = after;
    turn.known = true;
    if (std::abs(std::remainder(after - turn.sent, 360.0)) < kFacingStepDeg) return;
    auto& turned_at = npc_turned_at_[npc.actor_guid];
    if (now - turned_at < std::chrono::duration<double>(aoc::world::NpcWalk::kUpdatePeriod)) return;
    turned_at = now;
    turn.sent = after;
    send_npc_movement_to_watchers(npc, after, 0, 0, fight_update(true));
}

/// The turn rate an option's swing turns its creature at, `elapsed_s`
/// after its Rotate To was entered (`chase.tree_turn_rate`; the caller's
/// clock is `NpcFight::turn_began`, which a swing starts unless it is a
/// follow-up whose edge `keeps_turn`): its own state's Rotate To speed
/// while that Rotate To still turns it (`aoc::world::state_turn_rate`: for
/// `turn_for_s` where the tree sets one, the whole swing otherwise), 0
/// where it has none or its time is up; the chase's own for a legacy
/// rotation (no option), or with the switch off.
double GameServer::swing_turn_rate(const aoc::world::NpcPlanOption* option, double elapsed_s) const {
    const auto& chase = creature_ai().chase;
    if (!option || !chase.tree_turn_rate) return chase.turn_rate_deg_s;
    return aoc::world::state_turn_rate(option->turn_deg_s.value_or(0.0), option->turn_for_s, elapsed_s);
}


/// Where a creature the fight may move belongs: a GM spawn's placement
/// (`gm_spawn_book_`), already stood at its own standing height whichever
/// way it was placed -- the GM's own floor for `!spawnmonster`, its own
/// rest height for `!event`/`!boss`'s authored position (`spawn_for_gm`,
/// game_server.h) -- or a population creature's, corrected up to its own
/// rest height (`aoc::world::population_rest_height_cm`,
/// world/standing_height.h) here rather than for the whole population at
/// load -- lazily, the way a first open corrects it too
/// (monster_population.inl): lifted, and lowered too unless the instance
/// does not snap to the ground (ExactLocation,
/// design/population-snapping.json). Nothing for anything else, which never
/// moves. Under `client_mu_`.
///
/// With `collision.enabled` a population creature's home is where its
/// placement stands it on the ground the landscape and the structures make
/// (`spawn_ground`, worked out once per placement): its first open, every
/// respawn, every walk home and every leash to its placement go there,
/// on a floor and out of every rock. A placement whose floor neither file
/// has keeps the rest-height rule above.
std::optional<aoc::world::NpcPlacement> GameServer::home_of(const aoc::world::NpcCombatant& npc) {
    if (const auto it = population_actors_.find(npc.actor_guid); it != population_actors_.end()) {
        auto home = it->second.placement;
        if (const auto* ground = spawn_ground(home); ground && ground->known) {
            home.x_cm = ground->x;
            home.y_cm = ground->y;
            home.z_cm = ground->z;
            return home;
        }
        home.z_cm = aoc::world::population_rest_height_cm(home.z_cm, terrain().ground(home.x_cm, home.y_cm),
            aoc::world::standing_height_of(home.monster_definition),
            population_lowers(home));
        return home;
    }
    return gm_spawn_book_.placement(npc.id);
}


/// A creature whose fight is forgotten outright walks back to where it
/// belongs (`home_of`), at its tree's own SpeedModifier of its run
/// (`leash_walk_factor`; retail's guard walked home at its own) -- and to
/// its height. Not retail's own leash walk
/// (`walk_to_leash_point`, below, is that: to where the fight began, not
/// to the placement, and it does the arrival reset this does not) --
/// this is `!calm`'s instant forgetting, and the fallback for a creature
/// with no leash point recorded yet (`world/npc_leash.h`'s own "nothing
/// to leash from"). Nothing for one within a metre of it, for one that
/// never moves or cannot run, or for one a GM is walking. Under
/// `client_mu_`.
///
/// Along its own footsteps when `leash_walk.along_footsteps` is on
/// (`footsteps_back`), and -- `heal.on_walk_home` -- whole again when it
/// gets there or, going nowhere, at once (`arrive_home`): a fight that
/// ends this way is never left at partial health.
void GameServer::walk_home(const aoc::world::NpcCombatant& npc) {
    npc_leash_.forget(npc.actor_guid);   // the fight it was measured for is over
    ambient_walk_.yield(npc.actor_guid);   // an ambient walk gives way, or the line below would leave it walking
    const auto it = npc_walkers_.find(npc.actor_guid);
    if (it != npc_walkers_.end() &&
        !aoc::world::LeashReturnPolicy::may_preempt_for_return(
            {it->second.leash, it->second.home, !it->second.client_key.empty()}))
        return;
    const auto home = home_of(npc);
    const double speed = run_speed(npc) * leash_walk_factor(npc);
    const double distance = home ? std::hypot(home->x_cm - npc.x, home->y_cm - npc.y) : 0.0;
    if (!home || !(speed > 0) || distance < 100.0) {
        if (it != npc_walkers_.end()) stop_walk(npc);   // a chase or a step back, ended on its update at rest
        arrive_home(npc);
        return;
    }
    const auto way = way_back(npc, home->x_cm, home->y_cm, home->z_cm);
    walk_to_place(npc, way.end.x, way.end.y, way.end.z, speed, 0, &NpcWalker::home, "walks home",
                  std::nullopt, way.via);
}


/// How much of its run a creature walks home and leashes at: its tree's
/// own AoCSTT_Movement SpeedModifier (`leash_walk.tree_speed`: 1.0 for
/// 63,621 placements, the bear's 2.0, a few 3.0; protocol-ref's default
/// 1.0, SEEN), 1.0 for a creature with no plan, or -- the switch off --
/// the playtest brain's `leash_walk.legacy_speed_factor`, 1.5. A snare
/// and MoveSpeedMult still scale it step by step (`fight_walk_scale`).
double GameServer::leash_walk_factor(const aoc::world::NpcCombatant& npc) {
    const auto& walk = creature_ai().leash_walk;
    if (!walk.tree_speed) return walk.legacy_speed_factor;
    const auto* plan = npc_plan(npc);
    return plan && plan->leash ? std::max(0.0, plan->leash->walk_speed_modifier) : 1.0;
}


/// A walk home is over -- arrived, or nowhere to go: the way back is
/// spent, and with `heal.on_walk_home` a creature that holds no fight
/// any more is whole again (`restore_full_health`).
void GameServer::arrive_home(const aoc::world::NpcCombatant& npc) {
    npc_footsteps_.erase(npc.actor_guid);
    npc_chase_cursors_.erase(npc.actor_guid);
    if (!creature_ai().heal.on_walk_home || npc_aggro_.find(npc.actor_guid)) return;
    if (restore_full_health(npc))
        spdlog::info("[Movement] {} is home at ({:.0f}, {:.0f}, {:.0f}): full health", npc.id, npc.x, npc.y,
                     npc.z);
}


/// Retail's own leash walk (docs/creature-leash.md; world/npc_leash.h):
/// once `NpcLeash::tick` has committed, the creature walks to where its
/// fight began -- `npc_leash_.point`; the placement only for a tree whose
/// leash goes to its SpawnLocation -- at its tree's own SpeedModifier of
/// its run (`leash_walk_factor`: AoCSTT_Movement's SpeedModifier,
/// protocol-ref's 1.0 by default, the bear's 2.0, read per class into
/// design/creature-ai-records.json since hotfix 2). The playtest brain's
/// 1.5 is `leash_walk.legacy_speed_factor`, with `leash_walk.tree_speed`
/// off.
///
/// Never re-aimed, the same as `walk_home`: the point does not move once
/// recorded. Nothing for a creature with no point recorded (nothing to
/// leash from -- `NpcLeash::tick` never returns true for one either),
/// one already walking there, or one a GM's own `!walk` or an existing
/// walk home is carrying. A creature that cannot run -- the Cyclops
/// shaman's totem, 0 cm/s -- and one already at its point walk nowhere:
/// the walk stops on its first step, still the update at rest and the
/// arrival reset, which is all a leash it committed to has left to do.
/// The stop turns it to its placement's own facing, the way it is to
/// stand once it is home (`NpcWalk::stop_yaw_deg`). Under `client_mu_`,
/// from the combat tick.
void GameServer::walk_to_leash_point(const aoc::world::NpcCombatant& npc) {
    const auto* point = npc_leash_.point(npc.actor_guid);
    if (!point) return;
    // No yield here: the combat tick took the creature from its stroll before it acted on the course.
    const auto it = npc_walkers_.find(npc.actor_guid);
    if (it != npc_walkers_.end() && it->second.leash) return;
    // A GM's own walk, or a walk home, left alone; any combat or ambient walk
    // (chase, step back, ambient, lunge, push) gives way to the leash.
    if (it != npc_walkers_.end() &&
        !aoc::world::LeashReturnPolicy::may_preempt_for_return(
            {it->second.leash, it->second.home, !it->second.client_key.empty()}))
        return;
    if (it != npc_walkers_.end() && it->second.ambient) ambient_walk_.yield(npc.actor_guid);
    const auto home = home_of(npc);
    // Which trigger committed it, in the line that says it goes
    // (`NpcLeash::cause`).
    const char* said = "leashes home";
    switch (npc_leash_.cause(npc.actor_guid)) {
    case aoc::world::LeashCause::PastPoint: said = "leashes home (too far from where its fight began)"; break;
    case aoc::world::LeashCause::PastTarget: said = "leashes home (its target too far away)"; break;
    case aoc::world::LeashCause::NoTarget: said = "leashes home (no target left)"; break;
    case aoc::world::LeashCause::NavAbuse: break;
    case aoc::world::LeashCause::None: break;
    }
    const std::string nav_abuse =
        fmt::format("leashes home (could not reach its target for {:.1f} s)", creature_ai().evade.unreachable_seconds);
    if (npc_leash_.cause(npc.actor_guid) == aoc::world::LeashCause::NavAbuse) said = nav_abuse.c_str();
    // At its tree's own SpeedModifier of its run (`leash_walk_factor`),
    // along its own footsteps (`footsteps_back`) or the navmesh's corners
    // (`way_back`), stopping at its tree's own ArrivalDistance.
    const auto* plan = npc_plan(npc);
    const double arrival = plan && plan->leash ? std::max(0.0, plan->leash->arrival_cm) : kLeashArrivalCm;
    // What its leash takes off and puts back before the walk (W37/W42, `NpcCombatPlan::leash_effects`):
    // Skla'Risha's ResetState and ReapplyCalicheCarapace.
    if (plan && !aoc::config::dev_settings::flag("AOC_TREE_SELF_EFFECTS_OFF"))
        for (const auto& self : plan->leash_effects) hold_npc_self_effect(npc.actor_guid, self, "its leash");
    // Reset dynamic world-boss encounter state on leash: clear invulnerability/untargetability (Skla'Risha
    // submerge / Firebrand flight), kill Firebrand minions & fade patches, and pick up Tumok's planted tree.
    if (npc.invulnerable || npc.not_targetable) {
        set_npc_targetability(npc.actor_guid, /*invulnerable=*/false, /*not_targetable=*/false);
    }
    if (firebrand_encounter_ && firebrand_encounter_->has_encounter(npc.actor_guid)) {
        auto* fight = npc_aggro_.find(npc.actor_guid) ? &npc_aggro_.fight(npc.actor_guid) : nullptr;
        firebrand_encounter_->on_boss_reset(npc.actor_guid, fight ? &fight->dragon : nullptr);
    }
    if (attached_characters_.is_planted(npc.actor_guid)) {
        const auto tree = attached_characters_.attached_of(npc.actor_guid);
        if (attached_characters_.pickup(npc.actor_guid) && tree) npc_aggro_.forget(*tree);
    }
    if (tumok_mushrooms_) tumok_mushrooms_->on_owner_reset(npc.actor_guid);
    const auto way = way_back(npc, point->x_cm, point->y_cm, point->z_cm);
    walk_to_place(npc, way.end.x, way.end.y, way.end.z, run_speed(npc) * leash_walk_factor(npc), arrival,
                  &NpcWalker::leash, said,
                  home ? std::optional<double>(home->yaw_deg) : std::nullopt, way.via);
}


/// A leashing creature reaches its point: retail's own Idle-enter reset
/// (protocol-ref, defaults at protocol-ref) -- full health, hate
/// forgotten outright (`ClearHateAndAggro`), and idle at its placement's
/// own facing, since this server tracks no combat-start rotation of its
/// own to return it to: the walk's own stop already turned it that way
/// and sent the update that says so (`walk_to_leash_point`).
/// `NpcLeash::forget` empties the point, retail's own
/// `bEmptyLeashLocation`. Under `client_mu_`, from `tick_npc_movement`.
///
/// What the reset does is its tree's own (`leash.tree_reset`): the
/// AoCSTT_NpcBehaviorStateIdle it walks into sets full health and clears
/// hate unless its reset struct says otherwise (13 classes do: the Dunir
/// fighters keep their hate, the living geode does not heal). A creature
/// that keeps its hate forgets only its target and its soft claim -- and
/// whoever stands past its LeashDistance from it, whom it would only
/// leash from again on its next tick, for ever (SERVER).
void GameServer::arrive_at_leash_point(const aoc::world::NpcCombatant& npc) {
    const auto* plan = creature_ai().leash.tree_reset ? npc_plan(npc) : nullptr;
    const bool full_health = !plan || !plan->reset || plan->reset->full_health;
    const bool clear_hate = !plan || !plan->reset || plan->reset->clear_hate;
    npc_leash_.forget(npc.actor_guid);
    if (clear_hate) {
        npc_aggro_.forget(npc.actor_guid);
    } else if (npc_aggro_.find(npc.actor_guid)) {
        auto& fight = npc_aggro_.fight(npc.actor_guid);
        fight.target.clear();
        fight.claimed.clear();
        fight.forced.clear();
        fight.follow_up.clear();
        const double keep_within = npc_leash_distance_cm(npc);
        npc_aggro_.prune_hate(npc.actor_guid, [&](const std::string& key) {
            const auto* cs = clients_.find(key);
            if (!cs || !cs->position_current || !(keep_within > 0)) return false;
            const auto& at = *cs->position_current;
            const double dx = at[0] - npc.x, dy = at[1] - npc.y, dz = at[2] - npc.z;
            return std::sqrt(dx * dx + dy * dy + dz * dz) <= keep_within;
        });
        if (fight.hate.empty() && !fight.swinging) npc_aggro_.forget(npc.actor_guid);
    }
    npc_evade_.forget(npc.actor_guid);
    npc_chase_cursors_.erase(npc.actor_guid);
    npc_footsteps_.erase(npc.actor_guid);
    npc_detection_.clear_candidates(npc.actor_guid);
    const bool healed = full_health && restore_full_health(npc);
    spdlog::info("[Movement] {} reaches its leash point at ({:.0f}, {:.0f}, {:.0f}): {}, {}", npc.id, npc.x, npc.y,
                 npc.z, full_health ? (healed ? "full health" : "already whole") : "its tree keeps its health",
                 clear_hate ? "hate forgotten" : "its tree keeps its hate");
}


/// A player has walked into the creature: closer than the two capsules
/// and `kPersonalSpaceCm`. It steps back to `kStandOffCm` of air, at half
/// its run speed, still facing them -- and still swinging, since the
/// swing is the tick's and this is only a walk. A mob standing inside a
/// player is what left Double Strike answering "Error": the client could
/// not tell which way the target lay (playtest fb22f02b, where it was
/// 65 cm apart in the log).
///
/// Only as far back as `max_stand_off_cm` from them -- where the chase
/// stops: `kChaseIntoReach` of a legacy reach, or a plan's own arrival
/// (`chase_stop_cm`) -- and nothing for a
/// creature that cannot run, is already walking (a parked chase is not
/// walking), or whose target said
/// `!chase off`, which keeps creatures where they stand. A snare and
/// `MoveSpeedMult` slow it like any fight walk (`fight_walk_scale`).
/// Under `client_mu_`, from the combat tick.
void GameServer::step_back(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, double max_stand_off_cm) {
    ambient_walk_.yield(npc.actor_guid);   // a fighting creature is not on its stroll
    // A parked chase stands where it is like no walk at all: a step back
    // takes its place (and the chase starts afresh when it is over).
    if (const auto it = npc_walkers_.find(npc.actor_guid);
        it != npc_walkers_.end() && !(it->second.chase && it->second.walk.parked))
        return;
    auto* cs = hate_client(who.key);   // the owner's, for the pet (world/pet_hate.h)
    if (!cs || !cs->chased || !watching(*cs, npc)) return;
    const double body = npc.body_radius_cm > 0 ? npc.body_radius_cm : kDefaultBodyRadiusCm;
    double away_x = npc.x - who.x_cm, away_y = npc.y - who.y_cm;
    const double gap = std::hypot(away_x, away_y);
    if (gap >= body + aoc::world::kPlayerCapsuleRadiusCm + kPersonalSpaceCm) return;
    const double stand_off = std::min(body + aoc::world::kPlayerCapsuleRadiusCm + kStandOffCm, max_stand_off_cm);
    if (stand_off <= gap + 1.0) return;
    const double speed = run_speed(npc) * kStepBackSpeedFactor;
    if (!(speed > 0)) return;
    if (gap > 1.0) {
        away_x /= gap;
        away_y /= gap;
    } else {
        // Standing exactly on the player: back the way it faces from.
        const double yaw = npc_facing(npc) * 3.14159265358979323846 / 180.0;
        away_x = -std::cos(yaw);
        away_y = -std::sin(yaw);
    }
    NpcWalker walker;
    walker.walk = aoc::world::start_walk(npc.x, npc.y, npc.z, who.x_cm + away_x * stand_off,
                                         who.y_cm + away_y * stand_off, speed, kStepBackSeconds, 0,
                                         npc_facing(npc));
    walker.back = true;
    walker.last_step = std::chrono::steady_clock::now();
    spdlog::info("[Movement] {} steps back from {}: {:.0f} cm apart, to {:.0f}", npc.id, who.key, gap,
                 stand_off);
    npc_walkers_.insert_or_assign(npc.actor_guid, std::move(walker));
}


/// A push carries the creature down its path (`aoc::combat::creature_push`):
/// the client never moves a creature from the push's crowd-control state,
/// so the server walks it there, over the ground, to every watcher, facing
/// the way it faced (docs/abilities.md, "Who moves a pushed creature"). It
/// takes the place of whatever walk it had; a chase starts afresh once it
/// has come to rest, and nothing but the ground or its death cuts it short.
/// A path that goes nowhere -- a push weaker than the braking -- starts
/// nothing. Under `client_mu_`, from the effect relay.
void GameServer::push_creature(const aoc::world::NpcCombatant& npc, const aoc::combat::CreaturePush& push, std::string_view by) {
    if (!(push.path.length_cm() >= 1.0)) {
        spdlog::info("[Combat] {} on {}: pushed 0 cm (the push is weaker than its braking)", by, npc.id);
        return;
    }
    const double heading = push.heading_deg * 3.14159265358979323846 / 180.0;
    const double length = push.path.length_cm();
    NpcWalker walker;
    // At the first step's own pace: no pace at all would read as arrived.
    walker.walk = aoc::world::start_walk(npc.x, npc.y, npc.z, npc.x + std::cos(heading) * length,
                                         npc.y + std::sin(heading) * length,
                                         push.path.travelled_at(aoc::combat::PushPath::kStepS)
                                             / aoc::combat::PushPath::kStepS,
                                         push.path.seconds() + aoc::world::NpcWalk::kUpdatePeriod, 0,
                                         npc_facing(npc));
    walker.push = true;
    walker.push_path = push.path;
    walker.push_started = walker.last_step = std::chrono::steady_clock::now();
    walker.push_facing_deg = npc_facing(npc);
    walker.push_from_x = npc.x;
    walker.push_from_y = npc.y;
    spdlog::info("[Combat] {} on {}: pushed {:.0f} cm toward {:.1f} over {:.2f} s, from ({:.0f}, {:.0f}, {:.0f})",
                 by, npc.id, length, push.heading_deg, push.path.seconds(), npc.x, npc.y, npc.z);
    npc_walkers_.insert_or_assign(npc.actor_guid, std::move(walker));
}


/// The line a push's end logs: how far the creature really went, which the
/// ground may have cut short of its path.
void GameServer::end_push(const aoc::world::NpcCombatant& npc, const NpcWalker& walker, std::string_view how) {
    spdlog::info("[Movement] {} {} after its push at ({:.0f}, {:.0f}, {:.0f}): {:.0f} of {:.0f} cm", npc.id, how,
                 npc.x, npc.y, npc.z, std::hypot(npc.x - walker.push_from_x, npc.y - walker.push_from_y),
                 walker.push_path.length_cm());
}


/// A creature stands back up where it belongs, not where it fell: a chase
/// can take it anywhere, and a respawn leaves x/y alone. One update at
/// rest there to every connection that has it open, without handle 31
/// (`fight_update`): the stamp the client holds stays the one it had, so
/// it has no time to smooth over and draws the creature at home at once.
/// Stamped, a respawn within 30 m (`NetworkNoSmoothUpdateDistance` 3000,
/// this client's own; protocol-ref) would be slid home, idle, over up to
/// 1.5 s (docs/creature-ai.md, "Smoothing"). A population creature never
/// comes here as a move: its corpse was closed, and it is opened again
/// at home. Whatever walk or leash it had is over.
/// Under `client_mu_`, from the combat loop's respawn pass.
void GameServer::respawn_at_home(aoc::world::NpcCombatant& npc) {
    npc_walkers_.erase(npc.actor_guid);
    npc_leash_.forget(npc.actor_guid);
    // An in-place respawn leaves its channel open: it stands up as its class, and the client that has it is told
    // (creature_alignments.inl). The forget below says nothing; the roads that close the channel first only forget.
    creature_alignments_.restore(npc.actor_guid);
    forget_creature_ai(npc.actor_guid);
    npc_aggro_.forget_ignores(npc.actor_guid);
    // A new spawn: its set level is rolled again (`npc_notice_radius`),
    // and its tree's own clock starts again (a plan's `min_tree_s`).
    ++npc_spawn_counts_[npc.actor_guid];
    npc_stood_up_at_[npc.actor_guid] = std::chrono::steady_clock::now();
    npc.moving = false;
    // Nothing has moved it off its placement, so it has no way home to make: its first open grounds it, as it does
    // every creature the load stood (`tick_monster_population`). A gate's first pass closes thousands no player has
    // been near, and their floors (`spawn_ground`) are not worth a held combat thread.
    if (const auto* placement = npc_population_placement(npc.actor_guid);
        placement && npc.x == placement->x_cm && npc.y == placement->y_cm)
        return;
    const auto home = home_of(npc);
    if (!home) return;
    if (std::hypot(home->x_cm - npc.x, home->y_cm - npc.y) < 100.0 && std::abs(home->z_cm - npc.z) < 100.0) return;
    npc.x = home->x_cm;
    npc.y = home->y_cm;
    npc.z = home->z_cm;
    npc_combat_.moved(npc.actor_guid);
    npc_facing_[npc.actor_guid] = home->yaw_deg;
    send_npc_movement_to_watchers(npc, home->yaw_deg, 0, 0, NpcMoveOptions{});
    spdlog::info("[Movement] {} stands back up where it belongs", npc.id);
}


/// A hit whose own record teleports what it struck (world/npc_teleport.h;
/// docs/grapple-pull.md): `Tank_Grapple_Teleport_Hit`, the one this
/// server knows, stands the creature in one step where
/// `InFrontOfInstigator`'s script puts it -- 300 cm past both capsules
/// ahead of the tank that landed it, on the ground there, turned to face
/// the tank -- and ends whatever walk it was on (`apply_teleport`), so
/// the fight's next chase, lunge or leash walk starts from where it now
/// stands. The tank is where its own moves last put it, facing their yaw
/// (`cs.position_current`, `cs.facing_deg`), which stands in for its
/// actor rotation (docs/grapple-pull.md, "Not settled" 1).
///
/// Every connection that has the creature open is sent the one update at
/// rest that says so, in the fight's own shape: no RPC, no velocity
/// override, and nothing to the tank beyond the hit's own confirmation.
/// Retail's kept the creature's walking velocity; this one stops, since
/// the walk that velocity belonged to is over. And it goes reliably where
/// retail's went unreliably: this server never resends a lost movement
/// update (docs/replicated-movement.md), and a creature that does not move
/// on afterwards -- in reach of the tank already, or held by a lock --
/// would stay drawn where it stood until it did, the reason the fight's
/// own stop goes reliably too (`send_npc_movement_to_watchers`). Unlike
/// retail's it carries no handle 31 (`fight_update`): retail's creature
/// was walking, stamped 62.5 ms before, and the client spread the jump
/// over at most 0.3 s; one standing in a swing has a stamp seconds old,
/// and a fresh one would have the client slide it the 4 m, idle, over
/// 1.5 s. Unstamped, a standing creature is put there at once and a
/// walking one is slid over what is left of its 0.3 s, as retail's was.
/// Nothing for a creature already dead, or while the tank's own position
/// is not known. Under `client_mu_`, from `land_hit`.
void GameServer::teleport_struck(const ClientState& cs, const std::string& client_key, uint64_t actor,
                     uint64_t hit_record) {
    if (!aoc::world::teleports_in_front_of_instigator(hit_record)) return;
    auto* npc = npc_combat_.mutable_find(actor);
    if (!npc || !npc->alive()) return;
    if (aoc::world::ignores_crowd_control(npc->monster_definition)) return;
    if (!cs.position_current) {
        spdlog::warn("[Movement] {} is not teleported: the server does not know where {} stands",
                     npc->id, client_key);
        return;
    }
    const auto& at = *cs.position_current;
    // With `grounding` on, the tank's own grounded floor stands for its
    // z: a grapple landed mid-jump stands the creature on the floor the
    // tank jumped from, not in the air beside it (docs/creature-ai.md).
    double tank_z = at[2];
    if (creature_ai().grounding.enabled)
        if (const auto ground = contender_floor(cs, std::chrono::steady_clock::now());
            ground.grounded && ground.floor_cm)
            tank_z = *ground.floor_cm + aoc::world::kPlayerStandingHeightCm;
    const aoc::world::TeleportAnchor tank{at[0], at[1], tank_z, cs.facing_deg,
                                          aoc::world::kDefaultNpcBodyRadiusCm};
    auto to = aoc::world::in_front_of_instigator(
        tank, npc->body_radius_cm, aoc::world::standing_height_of(npc->monster_definition), terrain());
    // On a floor and out of every rock where the landscape alone would
    // stand it in one (`collision.enabled`; `aoc::world::place_spawn`
    // within `kInFrontOfInstigatorFloorSearchCm`, the floor under the spot)
    // -- but for a creature a table kept on a floor neither file has
    // (`platform_kept`), which keeps the tank's height: `place_spawn` would
    // lift it off the Ursine Caves' floor onto the hill over it
    // (`aoc::world::set_down_spawn`).
    if (creature_ai().collision.enabled) {
        const double standing = aoc::world::standing_height_of(npc->monster_definition);
        auto placed = aoc::world::set_down_spawn(
            world_ground(), to.x_cm, to.y_cm, to.z_cm, standing,
            npc_agent(*npc), aoc::world::kInFrontOfInstigatorFloorSearchCm, on_node_platform(*npc),
            platform_kept(*npc));
        // Retail BP_TeleportToInstigatorScript::GetFinalTeleportTransform
        // (docs/grapple-pull.md:143-146): when the desired point has no valid
        // ground within RadialTolerance (100 cm) and VerticalTolerance (200 cm),
        // retry around the anchor's own location, facing the tank's forward
        // (:211-212); a floor too far off there too is no teleport (:217-218, #1719).
        const double tank_feet = tank_z - aoc::world::kPlayerStandingHeightCm;
        const bool too_far = aoc::world::pull_floor_too_far(placed, tank_feet, standing);
        if ((!placed.known || too_far) && !platform_kept(*npc)) {
            const auto at_anchor = aoc::world::set_down_spawn(
                world_ground(), tank.x_cm, tank.y_cm, tank_z, standing,
                npc_agent(*npc), aoc::world::kInFrontOfInstigatorFloorSearchCm, on_node_platform(*npc),
                false);
            if (at_anchor.known && !aoc::world::pull_keeps_height(at_anchor) &&
                !aoc::world::pull_floor_too_far(at_anchor, tank_feet, standing)) {
                placed = at_anchor;
                to.yaw_deg = tank.yaw_deg;
            } else if (too_far) {
                spdlog::info("[Movement] {} is not teleported: the floor in front of {} is {:.0f} cm off the tank's, "
                             "past the pull's {:.0f} cm, and none is at the tank's own spot", npc->id, client_key,
                             placed.z - standing - tank_feet, aoc::world::kInFrontOfInstigatorVerticalToleranceCm);
                return;
            }
        }
        if (placed.known && aoc::world::pull_keeps_height(placed))
            spdlog::info("[Movement] {}'s pull: the only floor is {:.0f} cm down, past the settle's reach; kept at the tank's height",
                         npc->id, to.z_cm - placed.z);
        to = aoc::world::pull_destination(to, placed);
    }
    const double moved = std::hypot(to.x_cm - npc->x, to.y_cm - npc->y);
    aoc::world::apply_teleport(*npc, to, npc_walkers_, npc_facing_);
    npc_combat_.moved(npc->actor_guid);
    npc->moving = false;
    send_npc_movement_to_watchers(*npc, to.yaw_deg, 0, 0, NpcMoveOptions{.reliable = true});
    spdlog::info("[Movement] {} is teleported in front of {}: {:.0f} cm, to ({:.0f}, {:.0f}, {:.0f}) "
                 "facing {:.1f}", npc->id, client_key, moved, to.x_cm, to.y_cm, to.z_cm, to.yaw_deg);
}


double GameServer::ambient_now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}


/// design/population-ambient.json, read once when the first creature asks. A file that cannot be read is said once and
/// every placement stands (`AmbientCatalog::load` never throws).
const aoc::world::AmbientCatalog& GameServer::ambient_catalog() {
    if (!ambient_catalog_) {
        ambient_catalog_.emplace(aoc::world::AmbientCatalog::load_from_design(config_.design_directory));
        if (!ambient_catalog_->problem().empty())
            spdlog::warn("[Movement] Ambient walk: {}; every creature stands", ambient_catalog_->problem());
        else
            spdlog::info("[Movement] Ambient walk: {} rows and {} classes from {}", ambient_catalog_->rows(),
                         ambient_catalog_->classes(), aoc::world::AmbientCatalog::kFile);
    }
    return *ambient_catalog_;
}


/// Whether anything but its stroll has the creature: a fight on its map, or a walk of any other kind (a chase, the walk
/// home, the leash, a GM's `!walk`).
bool GameServer::ambient_busy(uint64_t actor) {
    if (npc_aggro_.find(actor)) return true;
    const auto walking = npc_walkers_.find(actor);
    return walking != npc_walkers_.end() && !walking->second.ambient;
}


/// Where the creature stands: x, y and the feet z (`npc.z` less the standing height, as the path check and the leg-open test take
/// them). The wander's first path check starts here, whatever the pivot its points are drawn from (#46, R3).
aoc::world::AmbientPoint GameServer::ambient_standing(const aoc::world::NpcCombatant& npc) {
    return aoc::world::AmbientPoint{npc.x, npc.y, npc.z - aoc::world::standing_height_of(npc.monster_definition)};
}


/// A connection has opened a population creature (monster_population.inl): registered when its placement walks. A wander's
/// waypoints are built round the placement's spawn (`home_of`: the spawn on the ground, the pivot of retail's wander, SpawnLocation).
/// The plan holds the Wander multiplier; a leg walks at the class's run speed x it (`ambient_start_leg`), and the creature's
/// own MoveSpeedMult (1.05 + 0.1 x rank) is applied by the walker tick (`fight_walk_scale`), as for every walk. The creature's own
/// position (`ambient_standing`) goes in with it: a patrol's route starts from it (Closest is measured from there,
/// Patrol_108.c:166-191); a wander does not read it. A wander's waypoints are not built here: the sweep that
/// finds its first leg due builds them, a few tries a sweep, its first path check starting where `standing` says it is then
/// (#46, E4). Already registered, a second connection's open changes nothing. One that is in a fight starts yielded.
void GameServer::ambient_creature_opened(const aoc::world::NpcCombatant& npc, const aoc::world::NpcPlacement& placement) {
    if (!creature_ai().ambient_walk.enabled || !npc.alive() || npc.dummy || !placement.monster_definition) return;
    const auto actor = npc.actor_guid;
    if (ambient_walk_.state(actor)) {
        // A patrol woken before any client opened it may already be mid-walk: clear `sent_move` so the next tick
        // sends a moving update right away to the newly opened client even when `move_thin` is on.
        if (const auto w = npc_walkers_.find(actor); w != npc_walkers_.end() && w->second.ambient)
            w->second.sent_move = {};
        return;
    }
    // One a player can talk to stands (`placement.interactable`: a quest giver's or vendor's dialogue input). No source says
    // retail's keeps walking through a dialogue, and `distance_to_trader` closes the window (dialogue.inl) the moment a walker
    // takes the NPC out of its reach. Lionguard Huttle (spawn 0x5429e540ef380024) is the known case.
    if (placement.interactable) return;
    const auto plan = ambient_catalog().resolve(placement.spawn_record, placement.monster_definition->class_path);
    if (!plan.walks) return;
    const auto home = home_of(npc);
    const aoc::world::AmbientPoint pivot{home ? home->x_cm : placement.x_cm, home ? home->y_cm : placement.y_cm};
    if (!ambient_walk_.begin(actor, plan, pivot, ambient_standing(npc), ambient_now_s())) return;
    // A connection has it open now: the answer gathered before (nobody watched it, which is what ended its last
    // sweep) would end this one at the next pass.
    watched_population_.insert(actor);
    if (ambient_busy(actor)) ambient_walk_.yield(actor);
}


/// Where the leg from `from` to `to` ends for this creature as `plan` walks it, nullopt when it is blocked: the wander
/// generator's check of every waypoint (docs/creature-ambient-walk.md "Generation"). It walks the leg as the walker will
/// (`ambient_leg_walk`): the creature's own stride, the plan's arrival and the walker's time budget. The spot it returns (x, y,
/// feet z) is where the next check starts. The stride is the nominal one -- run speed x the plan's multiplier x MoveSpeedMult
/// x `NpcWalk::kUpdatePeriod`; a late pass of the walker steps longer, never shorter. A leg that has to be walked at no speed
/// is blocked, as `ambient_start_leg` would fail it. An unknown creature is clear, ending on the point.
std::optional<aoc::world::AmbientPoint> GameServer::ambient_path_clear(uint64_t actor, const aoc::world::AmbientPoint& from,
                                                           const aoc::world::AmbientPoint& to,
                                                           const aoc::world::AmbientPlan& plan) {
    const auto* npc = npc_combat().find(actor);
    if (!npc) return aoc::world::AmbientPoint{to.x, to.y, from.z_cm.value_or(0.0)};
    const double speed_cm_s = run_speed(*npc) * plan.speed_multiplier;
    const double length = std::hypot(to.x - from.x, to.y - from.y);
    const double seconds = speed_cm_s > 0 ? length / speed_cm_s + aoc::world::kLegSlackS : 0.0;
    return ambient_leg_walk(*npc, from, to,
                            aoc::world::AmbientGroundCheck::Pace::of_walker(speed_cm_s, ambient_check_move_speed(*npc), seconds,
                                                                            plan.arrival_cm),
                            true);
}


/// The creature's own MoveSpeedMult for the check's stride. A generation asks up to 120 checks of one creature in a row, and
/// reading the base builds the creature's whole stat sheet (the walker keeps it for the same reason, `NpcWalker::move_speed_base`:
/// 5 % of the combat thread when every step read it), so the last one read is remembered -- for the stat inputs it was read
/// for (`MoveSpeedMemo`), not the guid: a reroll puts a new class, level and rank under the same actor.
float GameServer::ambient_check_move_speed(const aoc::world::NpcCombatant& npc) {
    if (const auto known = ambient_check_speed_.find(npc)) return *known;
    const float speed = move_speed_mult_base(npc);
    ambient_check_speed_.remember(npc, speed);
    return speed;
}


/// The leg from `from` to `to` walked at `pace` by `AmbientGroundCheck::walk` for this creature: the navmesh answers where it
/// covers both ends and has a floor under the creature there (`NavMesh::raycast`, seen from above); where it does not (no
/// navmesh, `navmesh.enabled` off, a region not read yet, an end off its tiles) the ground answers, a dry run of the straight
/// leg over the walker's own step (slide included) -- unless `ground_dry_run` is off, which leaves those cases clear at the
/// start's feet z (`ambient_nav_leg` asks only the navmesh). The start's feet are `from.z_cm`, else the creature's. The end
/// spot is where the creature would stand after the walk.
std::optional<aoc::world::AmbientPoint> GameServer::ambient_leg_walk(const aoc::world::NpcCombatant& npc, const aoc::world::AmbientPoint& from,
                                                         const aoc::world::AmbientPoint& to,
                                                         const aoc::world::AmbientGroundCheck::Pace& pace, bool ground_dry_run) {
    const auto& rule = creature_ai().collision;
    const aoc::world::AmbientGroundCheck check(nav_mesh(), world_ground(), rule.slide, rule.enabled && ground_dry_run);
    const double feet = from.z_cm.value_or(npc.z - aoc::world::standing_height_of(npc.monster_definition));
    const auto walked = check.walk({from.x, from.y, feet}, {to.x, to.y}, npc_agent(npc), nav_agent_of(npc), !on_node_platform(npc),
                                   pace);
    if (!walked.end) return std::nullopt;
    return aoc::world::AmbientPoint{walked.end->x, walked.end->y, walked.end->z};
}


/// Whether the first step of a leg to `target` gets anywhere on the ground: the step the walker takes one update period in,
/// judged as `ground_walker_step` judges a stuck one. A leg refused here sends nothing moving; run into the wall only at
/// its first tick it would send a moving update and then a stop (the first step has no time behind it and is never stuck).
bool GameServer::ambient_leg_open(const aoc::world::NpcCombatant& npc, const aoc::world::AmbientPoint& target, double speed_cm_s) {
    const auto& rule = creature_ai().collision;
    if (!rule.enabled) return true;
    const double distance = std::hypot(target.x - npc.x, target.y - npc.y);
    if (!(distance > 1.0)) return true;
    const double reach = std::min(distance, std::max(2.0, speed_cm_s * aoc::world::NpcWalk::kUpdatePeriod));
    const double to_x = npc.x + (target.x - npc.x) / distance * reach;
    const double to_y = npc.y + (target.y - npc.y) / distance * reach;
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    const auto stride = aoc::world::ground_stride(world_ground(), npc.x, npc.y, npc.z - standing, to_x, to_y, npc_agent(npc),
                                                  rule.slide, !on_node_platform(npc), nullptr);
    return !stride.stuck;   // a stride nothing here moves (`step.known` false) is never stuck
}


/// A leg: a walker of kind `ambient` from where the creature stands through `points` (a wander's is one), at `speed_multiplier` x
/// the definition's MaxRunSpeed (the plan carries the multiplier only), stopping `arrival_cm` short of the last. The points
/// after the first are the walker's `path`: `step_walk_path` turns at a corner with no stop and no update of its own. Its
/// height is the ground's, step by step (`ground_walker_step`), not a goal's: a waypoint's z only picks the nav floor, never the walker's height. The sweep has yielded the
/// service to anything that has the creature before it starts a leg (`AmbientWalkService::sweep`), so no other walker stands here.
void GameServer::ambient_start_leg(uint64_t actor, const std::vector<aoc::world::AmbientPoint>& points, double speed_multiplier,
                       double arrival_cm, bool patrol) {
    auto* npc = npc_combat_.mutable_find(actor);
    const double speed_cm_s = npc && npc->alive() ? run_speed(*npc) * speed_multiplier : 0.0;
    if (!(speed_cm_s > 0)) {
        ambient_walk_.leg_ended(actor, false, ambient_now_s(), points.size() - 1);
        return;
    }
    const auto& target = points.front();
    // One Detour search a chain at most: the creature to the chain's first point. Round a wall the corners go in front of
    // the chain; NoWay is a failed leg like a wall at the first step; no navmesh, Off, or a clear ray: the straight leg.
    // A patrol's rule only: a wander's leg stays straight inside its radius, as before the navmesh planned legs.
    const auto nav_leg = patrol ? ambient_nav_leg(*npc, target) : aoc::world::NavPlan{};
    if (nav_leg.way == aoc::world::NavWay::NoWay) {
        spdlog::debug("[Movement] {} has no navmesh way to ({:.0f}, {:.0f}): turn", npc->id, target.x, target.y);
        ambient_walk_.leg_ended(actor, false, ambient_now_s(), points.size() - 1);
        return;
    }
    std::vector<aoc::world::AmbientPoint> route;
    for (const auto& corner : nav_leg.corners) route.push_back({corner.x, corner.y, {}});
    route.insert(route.end(), points.begin(), points.end());
    if (!nav_leg.corners.empty())
        spdlog::debug("[Movement] {} goes round by {} corners to ({:.0f}, {:.0f})", npc->id, nav_leg.corners.size(), target.x,
                      target.y);
    if (!ambient_leg_open(*npc, route.front(), speed_cm_s)) {
        spdlog::debug("[Movement] {} has no way on towards ({:.0f}, {:.0f}): leg failed", npc->id, route.front().x,
                      route.front().y);
        ambient_walk_.leg_ended(actor, false, ambient_now_s(), points.size() - 1);
        return;
    }
    // The time the walk may take. The budget is ours, not retail's (retail's Enter/Tick do not read the task's timeout,
    // classes.hpp:10710-10711): the path's time at its own speed, twice over for a patrol's leg or a chain of several points (a
    // wander leg keeps its own time) because a ground slide loses distance that is never refunded (a single-point patrol leg
    // round a rock timed out at 1.0 x and turned a Loop for good), plus `aoc::world::kLegSlackS` for the ground's turns and the first step. A
    // blocked walk ends through `step_got_nowhere`, not through this. The check of a wander's point (`ambient_path_clear`) is given the
    // same budget.
    constexpr double kLegTimeFactor = 2.0;
    const double length = path_length_cm(route, npc->x, npc->y);
    const double seconds = (patrol || route.size() > 1 ? kLegTimeFactor : 1.0) * length / speed_cm_s + aoc::world::kLegSlackS;
    const auto& first = route.front();
    auto walker = start_walker(*npc, first.x, first.y, npc->z, speed_cm_s, seconds, route.size() == 1 ? arrival_cm : 0.0);
    walker.final_stop_short_cm = std::max(0.0, arrival_cm);
    walker.walk.slope = false;
    walker.ambient = true;
    walker.ambient_chain = points.size();
    for (std::size_t i = 1; i < route.size(); ++i) walker.path.push_back({route[i].x, route[i].y, npc->z});
    spdlog::debug("[Movement] {} strolls to ({:.0f}, {:.0f}) through {} points at {:.0f} cm/s", npc->id, points.back().x,
                  points.back().y, points.size(), speed_cm_s);
    npc_walkers_.insert_or_assign(actor, std::move(walker));
}


/// The service abandons a leg (a fight took the creature): its update at rest goes to the watchers and the walker goes. Only
/// an ambient walker: the fight's own is not the service's to cancel. Returns the points it had not reached, the one it was
/// walking to included (`walker.path` holds those behind it); 0 where there was no ambient walker.
std::size_t GameServer::ambient_cancel_leg(uint64_t actor) {
    const auto it = npc_walkers_.find(actor);
    if (it == npc_walkers_.end() || !it->second.ambient) return 0;
    const std::size_t queued = std::min(it->second.path.size(), it->second.ambient_chain - 1);   // corners are no chain points
    const std::size_t left = queued + 1;
    if (const auto* npc = npc_combat().find(actor); npc && npc->alive()) {
        send_npc_movement_to_watchers(*npc, walker_facing(it->second), 0, 0, fight_update(true));   // handle 67 = 0
        set_npc_moving(actor, false);
    }
    npc_walkers_.erase(it);
    return left;
}


/// The world's tick over the registered creatures (`AmbientWalkService::sweep`): none registered, nothing is done.
/// Every `kAmbientSweepEvery`, not every pass: the sweep asks every registered creature whether it lives, is watched and is
/// busy, ~9 % of the combat thread at 50 players (perf on the live server, 2026-11-02). Nothing in it is urgent: a fight
/// takes its creature itself (`yield`), a death forgets it (`forget`), a leg's end comes from the walker (`leg_ended`).
/// The sweep only catches a fight that is over, a leg lost to a teleport and a creature nobody watches, and starts the
/// legs that are due, whose delays are seconds.
void GameServer::index_patrol_route(uint64_t actor, const aoc::world::NpcPlacement& placement) {
    if (!creature_ai().ambient_walk.enabled || placement.interactable || placement.dummy || !placement.monster_definition) {
        unindex_patrol_route(actor);
        return;
    }
    const auto plan = ambient_catalog().resolve(placement.spawn_record, placement.monster_definition->class_path);
    if (plan.walks && plan.route)
        patrol_routes_.add(actor, plan.route, plan.route_strategy == aoc::world::PatrolStrategy::kLoop);
    else
        unindex_patrol_route(actor);
}


void GameServer::unindex_patrol_route(uint64_t actor) {
    patrol_routes_.remove(actor);
    active_patrol_routes_.erase(actor);
}


void GameServer::ambient_wake_patrol(aoc::world::NpcCombatant& npc, const aoc::world::NpcPlacement& placement) {
    if (!creature_ai().ambient_walk.enabled || !npc.alive() || npc.dummy || !placement.monster_definition) return;
    const auto actor = npc.actor_guid;
    if (ambient_walk_.state(actor) || placement.interactable) return;
    const auto plan = ambient_catalog().resolve(placement.spawn_record, placement.monster_definition->class_path);
    if (!plan.walks || !plan.route) return;
    // Mirror tick_monster_population's lazy grounding so a patrol woken before any client opens it starts on its floor.
    const auto home = home_of(npc);
    if (home && npc.x == placement.x_cm && npc.y == placement.y_cm) {
        npc.x = home->x_cm;
        npc.y = home->y_cm;
        npc.z = home->z_cm;
        npc_combat_.moved(actor);
    }
    const aoc::world::AmbientPoint pivot{home ? home->x_cm : placement.x_cm, home ? home->y_cm : placement.y_cm};
    if (!ambient_walk_.begin(actor, plan, pivot, ambient_standing(npc), ambient_now_s())) return;
    if (ambient_busy(actor)) ambient_walk_.yield(actor);
}


void GameServer::refresh_patrol_route_activity(std::chrono::steady_clock::time_point now) {
    if (now < patrol_route_scan_due_) return;
    patrol_route_scan_due_ = now + kPatrolRouteScanEvery;
    if (patrol_routes_.empty()) {
        active_patrol_routes_.clear();
        return;
    }
    const double base_radius = population_radius_cm_ > 0 ? population_radius_cm_ : population_file_radius_cm_;
    const double keep_radius = base_radius * aoc::world::MonsterPopulation::kCloseRadiusScale;
    std::vector<std::array<double, 2>> players;
    players.reserve(clients_.size());
    for (const auto& [key, cs] : clients_) {
        if (!aoc::net::population_views_due(aoc::net::SeatedConnection{
                cs.phase >= ClientState::CONNECTED, cs.world_bootstrap_complete, cs.bot,
                static_cast<bool>(cs.position_current)}))
            continue;
        players.push_back({(*cs.position_current)[0], (*cs.position_current)[1]});
    }
    patrol_routes_.near_players(players, keep_radius, active_patrol_routes_);
    for (const uint64_t actor : active_patrol_routes_) {
        if (ambient_walk_.state(actor) || population_gate_closed_.count(actor)) continue;
        const auto entry = population_actors_.find(actor);
        if (entry == population_actors_.end()) continue;
        auto* npc = npc_combat_.mutable_find(actor);
        if (!npc || !npc->alive() || npc->dummy) continue;
        ambient_wake_patrol(*npc, entry->second.placement);
    }
}


void GameServer::tick_ambient_walks() {
    if (!creature_ai().ambient_walk.enabled) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < ambient_sweep_due_) return;
    ambient_sweep_due_ = now + kAmbientSweepEvery;
    refresh_patrol_route_activity(now);
    ambient_walk_.sweep(ambient_now_s());
}

