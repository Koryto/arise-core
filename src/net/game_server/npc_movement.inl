// Included inside GameServer (net/game_server/game_server.h). A creature
// moving: "Creatures do not chase" (docs/open-defects.md). Stage 1 is two GM
// commands and the tick that drives the second; stage 2, at the bottom, is a
// GM spawn deciding for itself -- going after a target out of its reach, and
// walking home when the fight is over.
//
// What goes on the wire is retail's, and nothing else: one unreliable,
// non-partial bunch on the creature's own channel whose whole payload is
// one content block -- `NpcEmitter::movement_update`, pinned byte for byte
// to six updates of the retail guard that ran a Bard down
// (protocol/emit/captured_actor_movement.h). A walk sends one every 62.5 ms,
// by the clock, and ends with one at rest (world/npc_walk.h).
//
// feature/replicated-movement tried this first and lost every monster it
// moved. Its codec was right; the scale was not (tenths, where a Character
// is in hundredths -- the client divided by 100 and drew the creature at a
// tenth of its coordinates), it sent reliably, and it ran before the combat
// loop took `client_mu_`. Here all of it runs under `client_mu_`: the
// commands from the chat handler, the walk from the combat loop.
//
// The creature's server position moves with what is drawn: `!nudge` and
// every step of `!walk` write NpcCombatant x/y, which is what a swing's
// reach, a player's ability and a projectile are measured against. The GM
// commands move only a GM spawn, which is opened on the one connection that
// asked for it. The fight moves a population creature too (stage 2, at the
// bottom), and that takes the three things a creature every connection may
// see needs: each update goes to every connection that has it open
// (`send_npc_movement_to_watchers`), a connection that opens it later opens
// it where it stands (monster_population.inl), and a respawn stands it back
// up where it belongs (`respawn_at_home`).
//
// What the playtest branch's own creature brain did that this engine does
// not do another way came across as parts of it (merges of develop,
// 2026-09-27 and 2026-10-01), each a small part of this one rather than a
// second walker: a player who walks into a creature makes it step back to
// arm's length (`step_back`, fb22f02b); a creature held where it stands, or
// standing in reach, turns to face its target (`face_target`, ed23fcc0); a
// creature walked home at one and a half times its run (the playtest user's
// own tuning, `leash_walk.legacy_speed_factor` since hotfix 2, which walks it
// at its tree's own pace); and whether a creature is on the move is
// kept on it for `IsMoving(GetTarget())` (`set_npc_moving`, 8ddb21fc:
// Caltrops bite what walks through them). What both branches did, each its
// own way, is develop's here: the snare and `MoveSpeedMult` pace
// (`fight_walk_scale`), the gait bit on every update, the leash and its
// reset on arrival (which is where a creature is healed now), and the
// creature that goes home without turning round for anybody.

/// How a movement update goes out. The defaults are retail's shape;
/// each switch is one of the fallbacks the first live test runs in turn
/// when nothing moves (docs/open-defects.md, "Creatures do not chase").
struct NpcMoveOptions {
    bool reliable = false;            // `reliable`: a reliable bunch instead
    bool replicate_movement = false;  // `h2`: bReplicateMovement in the update too
    bool server_time = false;         // `h31`: ReplicatedServerLastTransformUpdateTimeStamp
    double vz = 0.0;                  // vertical velocity cm/s (h7 + RepRootMotion h51)
    std::optional<uint8_t> replicated_mode;          // `h33`: packed ReplicatedMovementMode (13=Flying|8, 11=Falling|8, 10=NavWalking|8)
    std::optional<uint8_t> movement_input_override;  // `h67`: override CurrentMovementInput (e.g. 0 while airborne)
};

/// A walk a GM started, and whose connection it is shown on -- or a
/// fight's chase or walk home, which goes to every watcher and leaves
/// `client_key`, `from_x`/`from_y`, `sent` and `failed` alone: those are
/// the GM's report of their walk.
struct NpcWalker {
    std::string client_key;
    aoc::world::NpcWalk walk;
    NpcMoveOptions how;
    std::chrono::steady_clock::time_point last_step;
    double from_x = 0, from_y = 0;
    size_t sent = 0, failed = 0;
    bool chase = false;   // the fight's, aimed afresh every tick (`chase`)
    bool home = false;    // the fight's end, back to the placement (`walk_home`)
    bool back = false;    // a player walked into it: a step back, still facing them (`step_back`)
    // An out-of-combat leg of the ambient walk (`AmbientWalkService`, `ambient_start_leg`): it gives way to every walk above
    // (`AmbientWalkService::yield`), is shown to every watcher like them, and sends handle 67 on every update like every other walk.
    bool ambient = false;
    // The whole-creature leash, to where its own fight began rather than
    // its placement, never re-aimed (`walk_to_leash_point`,
    // world/npc_leash.h; docs/creature-leash.md).
    bool leash = false;
    // A swing's own `AoCAnimNotifyState_VelocityToLocation` window, aimed
    // afresh every tick like a chase, but never scaled by a snare or
    // `MoveSpeedMult` (`lunge`, docs/creature-lunges.md).
    bool lunge = false;
    // True for VEL_RelativeClicked leaps (e.g. Firebrand BurstingPounce): replicates MOVE_Falling | 8 (11) while
    // active and restores MOVE_NavWalking | 8 (10) on arrival/stop so client SetOverrideVelocity executes.
    bool lunge_falling = false;
    // Scripted ground walk to a fixed combat coordinate (e.g. Firebrand #146 Move to Location return to takeoff).
    bool move_to = false;
    // Which window it runs, by when it ends: what `NpcAggro::lunge_arrived`
    // marks used once the walk has stopped, so the window is not started
    // again (`tick_npc_movement`).
    std::chrono::steady_clock::time_point lunge_ends_at{};
    // A push carrying it away from a player (`push_creature`): along its own
    // path, at the pace the path gives it, never scaled by a snare or
    // `MoveSpeedMult`, facing the way it faced when it was pushed.
    bool push = false;
    aoc::combat::PushPath push_path;
    std::chrono::steady_clock::time_point push_started{};
    double push_facing_deg = 0;
    double push_from_x = 0, push_from_y = 0;   // where it stood, for the line its end logs
    // A movement lock, a snare that leaves nothing, or a MoveSpeedMult
    // debuff that leaves nothing, holds it where it stands.
    bool held = false;
    // The last share of each logged, so a change in one does not print
    // the other's message and neither prints on a tick nothing changed
    // (`tick_npc_movement`). One is always a valid untouched baseline
    // for the crowd-control share, so it starts there; the MoveSpeedMult
    // share's own untouched baseline is the creature's own
    // (`move_speed_mult_base`, 1.05 for an ordinary one, not 1), so it
    // starts unset and the first tick records it without logging --
    // there is nothing yet to say it changed from.
    float crowd_control_scale = 1.0f;
    std::optional<float> move_speed_scale;
    // The creature's own MoveSpeedMult (`move_speed_mult_base`), read at the walk's first step and kept: it depends on
    // the archetype, level and rank alone, and reading it builds the creature's whole stat sheet, which every step of
    // every walker did (perf on the live server, 2026-11-01: 5 % of the combat thread).
    std::optional<float> move_speed_base;
    // The floor the last ground step left the creature on, and where (`aoc::world::CreatureStep::floor`): the next step
    // stands on it instead of climbing at the same spot again, while the creature is still exactly there
    // (`ground_walker_step`). Anything that moves it otherwise -- a teleport, a push, a GM nudge -- leaves `floor_at`
    // behind, and the step climbs as before.
    std::optional<aoc::world::GroundFloor> floor;
    std::array<double, 3> floor_at{};
    // The rest of a route after the walk's own goal, and how far short of
    // the route's last point it stops (`aoc::world::step_walk_path`): a
    // grounded chase along a trail, or a leash walk and a walk home along
    // the creature's own footsteps (docs/creature-ai.md). Empty, with
    // the stop the walk started with, is the one straight walk there
    // always was.
    std::deque<aoc::world::WalkPoint> path;
    double final_stop_short_cm = 0;
    // An ambient leg's chain length (`ambient_start_leg`): `path` holds navmesh corners as well as the chain's points, so
    // the points a leg has left are `min(path.size(), ambient_chain - 1)`, never the path's size. At least 1 once set.
    std::size_t ambient_chain = 1;
    // A chase whose route ends at its target rather than where the
    // walked ground ends (`ChasePlan::ends_at_target`): what its arrival
    // is called in the log.
    bool ends_at_target = true;
    // What the ground does with its steps (`collision.enabled`;
    // world/creature_ground.h, `ground_walker_step`): stuck where
    // something stands in its way -- its stop sent once, its step tried
    // again each update period -- since when, and whether its walk has
    // stalled over the last window (sliding back and forth in a corner).
    // Either is a way it does not have: a chase's unreachable clock, a
    // walk home's `stuck_home_seconds`.
    bool ground_stuck = false;
    std::chrono::steady_clock::time_point ground_blocked_since{};
    std::chrono::steady_clock::time_point ground_retry_at{};
    aoc::world::GroundProgress ground_progress;
    bool ground_blocked() const { return ground_stuck || ground_progress.stalled; }
    // What its last moving update said, for `move_thin` (world/move_thin.h).
    aoc::world::MoveSent sent_move;
};
// All keyed by actor, all touched only under `client_mu_`.
std::map<uint64_t, NpcWalker> npc_walkers_;
std::map<uint64_t, double> npc_facing_;       // the yaw last sent
// The whole-creature leash: the point each fight began at, the three
// triggers this server can read, and whether a creature has committed to
// walking home (world/npc_leash.h; docs/creature-leash.md). Replaces a
// per-player prune keyed to the class's own `LeashDistance`, which read
// a whole-creature question as a hate-map one.
aoc::world::NpcLeash npc_leash_;
// `MoveSpeedMult` records found standing on a creature with no end,
// complained about once each (`aoc::world::move_speed_mult_without_end`):
// the same reason and the same shape as `endless_locks_`
// (net/game_server/npc_attacks.inl) -- the record is named, not the
// creature, since that is where a fault or a leftover design record
// would be.
std::set<std::string> endless_move_speed_mults_;
aoc::world::NpcWalkSpeedEvaluator npc_walk_speed_;
aoc::world::ContenderFloorCache contender_floor_cache_;

// This server's own creature AI switches (world/creature_ai_tuning.h,
// config/creature-ai.json, docs/creature-ai.md): every one ON by
// default, and every one OFF the code path the server had before it.
// Read once in `start()` (`load_creature_ai`), before the receive and
// combat threads run, and never written after, so both read it freely.
aoc::world::CreatureAiTuning creature_ai_;
const aoc::world::CreatureAiTuning& creature_ai() const;

/// `AOC_CREATURE_AI_TUNING` (config/dev_settings.h), resolved beside the
/// runtime the way `AOC_PLOTS_TUNING` is, and said in one line.
void load_creature_ai();

// Per creature, all keyed by actor and touched only under `client_mu_`:
// the evade clocks (world/npc_evade.h), where each chase is on its
// target's trail (world/npc_ground_chase.h), and the creature's own
// footsteps for the way back (world/npc_footsteps.h).
aoc::world::NpcEvade npc_evade_;
std::map<uint64_t, aoc::world::ChaseCursor> npc_chase_cursors_;
std::map<uint64_t, aoc::world::NpcFootsteps> npc_footsteps_;
// Hotfix 2's own per-creature state (docs/creature-ai.md), keyed and
// touched the same way: the players each one gathered to test
// (world/npc_perception.h), its adjusted aggro radius -- computed once per
// spawn, as retail computes AdjustedAggroRadius once (protocol-ref), and
// again if its level changes (`NpcNoticeRadii`) -- how
// many times it has stood up (the set level's roll), when it last stood up
// (a plan's `min_tree_s`), and the fraction of a health point its
// regeneration carries (world/npc_regen.h).
aoc::world::NpcDetection npc_detection_;
aoc::world::NpcNoticeRadii npc_adjusted_aggro_;   // npc_attacks.inl, `npc_notice_radius`
std::map<uint64_t, uint32_t> npc_spawn_counts_;
std::set<std::string> missing_aggro_curves_;
std::map<uint64_t, std::chrono::steady_clock::time_point> npc_stood_up_at_;
aoc::world::NpcRegeneration npc_regen_;

/// All of them forgotten: a death, a respawn, a despawn. A respawn, a reroll and a despawn are the three roads a
/// creature leaves the state a dialogue put it in (`respawn_at_home`, `reroll_population_actor`,
/// `retire_population_corpse`).
void forget_creature_ai(uint64_t actor);

/// A steady clock's time as seconds, the clock the player's trail keeps
/// (world/ground_trail.h).
static double steady_seconds(std::chrono::steady_clock::time_point at);

/// The moves a packet carried, onto the player's grounded trail
/// (world/ground_trail.h): each in order, grounded in MOVE_Walking or
/// MOVE_NavWalking -- the packed mode read as a ridden mount's is
/// (`aoc::world::grounded_movement_mode`: UE's ground-mode bit 3 aside,
/// a custom mode never). A teleport under way (its moves answered with a
/// correction) or a ride cuts it instead -- the next grounded move starts
/// a new segment. Called from the receive path for an in-order packet
/// whose position is trusted (game_server_receive.inl).
void feed_ground_trail(ClientState& cs, const std::vector<aoc::wire::PackedCharacterMove>& moves,
                       const aoc::net::EmberspringService::TeleportMoves& teleport, bool in_order);

/// What a creature can tell of the floor under a player, and whether it
/// may notice them (`aoc::world::contender_ground`, world/contender_ground.h;
/// docs/creature-ai.md): the heights file's ground, their grounded trail,
/// and -- riding -- the ridden mount's own moves (`ActiveMount::footing`).
/// Nothing known of somebody whose position is not known.
aoc::world::ContenderGround contender_floor(const ClientState& cs, std::chrono::steady_clock::time_point now);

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
double placement_slack_cm(const aoc::world::NpcCombatant& npc, double standing_cm);

/// A creature's own floor for its reach in three dimensions
/// (`NpcAggro::within_reach_3d`), or nothing for the flat reach
/// (`reach_3d` off).
std::optional<double> npc_reach_floor(const aoc::world::NpcCombatant& npc) const;

/// How much of the height between a creature and a player its reach does
/// not count, either way: a step's worth.
double npc_reach_slack_cm(const aoc::world::NpcCombatant&) const;

/// How much more it does not count for a player above it: its
/// placement's own slack while it still stands there
/// (`placement_slack_cm`) -- its real floor may be that much higher, never
/// lower -- and never so much that the two together pass
/// `blind_rise_max_cm`, the most any of its slack ever lifts it.
double npc_reach_slack_up_cm(const aoc::world::NpcCombatant& npc);

/// Full health, and every connection that has it open told so; false,
/// with nothing sent, for a corpse or one already whole. What the leash's
/// arrival, a walk home and a let-go creature each come to.
bool restore_full_health(const aoc::world::NpcCombatant& npc);

// How far from the player `!walk` stops. Retail's guard stood 233 cm off
// the Bard when it swung (packet 286); two metres is inside the reach of
// the goblin's swing, so walking up is also a test that the blow lands
// from where it is drawn.
static constexpr double kWalkStopShortCm = 200.0;
// How far `!nudge` looks for a creature when `!spawnmonster` has not
// named one.
static constexpr double kMoveSearchCm = 2000.0;
// A chase and the walk home both go at the creature's own MaxRunSpeed
// (`run_speed`): retail's guard walked home at its class's, and the
// 1800 cm/s it chased at is in no export (docs/open-defects.md). This is
// `NPCPawn`'s, a walk's own (world/npc_walk.h), for a creature whose own
// is not known.
static constexpr double kChaseSpeedCmS = aoc::world::NpcWalk{}.speed_cm_s;
// world/npc_ground_chase.h's, which the grounded chase stops at too.
static constexpr double kChaseIntoReach = aoc::world::kChaseIntoReach;
// Chosen, not read: the longest a chase or a walk home runs without
// being aimed again.
static constexpr double kChaseSeconds = 30.0;
// (The playtest brain's 1.5 times its run home, `kHomeSpeedFactor`, is
// config/creature-ai.json's `leash_walk.legacy_speed_factor` since
// hotfix 2; a creature walks home at its tree's own SpeedModifier,
// `leash_walk_factor`.)
// Closer than its own capsule, a player's (22 cm, docs/re/actor-capsules.json)
// and this much air, and the two bodies overlap: it backs off, at half
// its run speed, until there is `kStandOffCm` of air between them --
// still inside its reach (`step_back`; playtest fb22f02b).
static constexpr double kPersonalSpaceCm = 40.0;
static constexpr double kStandOffCm = 110.0;
static constexpr double kStepBackSpeedFactor = 0.5;
static constexpr double kStepBackSeconds = 2.0;
// A creature whose capsule is not known, for the step back: the playtest
// brain's own default.
static constexpr double kDefaultBodyRadiusCm = 34.0;
// AoCSTT_Movement's own ArrivalDistance for MoveToLeashLocation: 25.0 cm
// on every one of ST_Goblin, ST_Wolf, ST_Bear and ST_Guard_Soldier, and
// 182 of the 200 MoveToLeashLocation tasks the survey of the Drive's
// Population export finds (docs/creature-leash.md).
static constexpr double kLeashArrivalCm = 25.0;
// The LeashTransition's own Delay Task: ST_Goblin waits 0.1 s before
// leaving Combat for Leash (the Drive's Population export); ST_Wolf,
// ST_Bear and ST_Skeleton wait none, ST_Bandit_Raider_NoAccumulator and
// ST_Guard_Soldier 1.0 s. Each class's own is its plan's
// (design/creature-ai-records.json, `aoc::world::leash_rule`); this is
// what a class with no plan waits, the goblin's own (docs/creature-leash.md).
static constexpr double kLeashDelaySeconds = aoc::world::kLegacyLeashDelaySeconds;

/// How fast a creature runs, for a chase and a walk home: its class's own
/// `MaxRunSpeed` (MonsterDefinition::run_speed_cm_s), else NPCPawn's. At
/// its whole share: a snare's and a `MoveSpeedMult` modifier's own shares
/// come off it step by step (`tick_npc_movement`, `world::movement_scale`,
/// `aoc::world::move_speed_mult_scale`).
static double run_speed(const aoc::world::NpcCombatant& npc);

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
float move_speed_mult_base(const aoc::world::NpcCombatant& npc);

/// `MoveSpeedMult`'s own `value_min`/`value_max`
/// (design/stat-definitions.json:27142, :27144), read the way
/// `DamageMath::target_mitigation` reads Mitigation's -- `stats::
/// literal_bound`, since both are plain numbers, not expressions. Not a
/// verified retail clamp on this stat (world/move_speed_mult.h's own file
/// comment). Neither, without stat design loaded.
std::pair<std::optional<float>, std::optional<float>> move_speed_mult_bounds();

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
const aoc::world::TerrainHeights& terrain();
aoc::world::TerrainHeights terrain_;
bool terrain_loaded_ = false;

/// Where Verra_World_Master cuts visibility holes in its main landscape (cave mouths, carved town bowls):
/// `terrain/verra-holes.bin` (`tools/pak --terrain-holes`), unpacked beside `verra-heights.bin` by `aoc_terrain`.
/// Missing: empty, so WorldGround treats the main landscape as uncut as before.
const aoc::world::TerrainHoles& terrain_holes();
aoc::world::TerrainHoles terrain_holes_;
bool terrain_holes_loaded_ = false;

/// Secondary (non-main) LandscapeStreamingProxy floors (e.g. Ursine Caves' 63-quad landscape, #916/#938):
/// `terrain/verra-secondary-landscapes.bin` (`tools/pak --secondary-landscapes`), unpacked beside `verra-heights.bin`.
const aoc::world::SecondaryLandscapes& secondary_landscapes();
aoc::world::SecondaryLandscapes secondary_landscapes_;
bool secondary_landscapes_loaded_ = false;

/// Every placed piece of collision on Verra that blocks a pawn -- rocks,
/// cliffs, ruins, walls, bridges, floors (world/structure_collision.h) --
/// from `collision/verra-collision.bin` beside the runtime, which the
/// aoc_collision target unpacks out of Git LFS (docs/structure-collision.md).
/// The header and tables are read the first time this is asked, a tile's
/// placements and a mesh's triangles the first time a query reaches them.
/// Missing, or `collision.enabled` off, it is empty: the landscape alone,
/// as before.
const aoc::world::StructureCollision& structures();
aoc::world::StructureCollision structures_;
bool structures_loaded_ = false;
/// Reads the collision round the players before their creatures ask it (world/ground_warmer.h): the stall when a player
/// first comes into an area. After `structures_`, so it is gone (its thread joined) before the collision it reads.
std::unique_ptr<aoc::world::GroundWarmer> ground_warmer_;
std::chrono::steady_clock::time_point ground_warmed_at_{};

/// Every couple of seconds, from the combat pass: where the players are now, for the warmer to read round. Under
/// client_mu_. Off with the collision, or with AOC_GROUND_WARMER_OFF=1.
void warm_ground_near_players(std::chrono::steady_clock::time_point now);

/// The ground a creature stands on: the landscape (`terrain`) and the
/// structures on it (`structures`) together (world/world_ground.h), made
/// once. With `collision.navmesh_only` only the rocks retail's own
/// navmesh sees count.
const aoc::world::WorldGround& world_ground();
std::optional<aoc::world::WorldGround> world_ground_;
/// The landscape, its holes, the secondary landscapes, the node towns' own ground and the structures `options` counts.
aoc::world::WorldGround make_ground(const aoc::world::GroundOptions& options);

/// The landscape a body at (x, y) stands on: the world's ground's (`WorldGround::landscape_z`), which inside a node
/// town is the town's own where it is the higher, with `collision.enabled`; else the main landscape's heights.
std::optional<double> visible_landscape(double x, double y);

/// The agent a creature walks the ground as: the navmesh agent it walks (world/creature_ground.h `walking_agent`).
static aoc::world::GroundAgent npc_agent(const aoc::world::NpcCombatant& npc);

/// The node towns that stand on a landscape of their own, which neither
/// the heights file nor the collision has (`aoc::world::NodePlatforms`,
/// world/creature_ground.h): every typed node of the map in
/// design/city-nodes.json, its platform's footprint at its location and
/// yaw from config/world/node-platforms.json, read once. On one's own
/// landscape (`NodePlatforms::keeps`) a floor far down is the main
/// landscape under the town, not a creature's floor. Without the file, the
/// 750 m boxes as before (said in a warning).
const aoc::world::NodePlatforms& node_platforms();
std::optional<aoc::world::NodePlatforms> node_platforms_;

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
const aoc::world::SpawnGround* spawn_ground(const aoc::world::NpcPlacement& placement);
/// The same, worked out afresh and not kept: for a point the placement is only asked about (the load's spacing,
/// `aoc::world::space_population`).
aoc::world::SpawnGround place_population_spawn(const aoc::world::NpcPlacement& placement);
std::unordered_map<std::string, aoc::world::SpawnGround> spawn_ground_;
std::array<size_t, 6> spawn_ground_counts_{};

/// Where a player sent to the point (x, y, z) by a GM stands: on the floor nearest that z, as a spawn point stands a
/// creature (`aoc::world::place_spawn`, the landscape, a node town's own ground, the structures, a cave's floor), with
/// a player's capsule. A point under the ground comes up onto it; one inside a rock comes out beside it; one in the sky
/// drops onto what is under it. "Some teleports throw you under the ground, like the location-based traveller" (reported
/// 2026-11-10): the GM console's map and saved places and `!goto x y z` gave a z the player was held at and dropped from,
/// and a z under the terrain dropped them further in. With no floor of the two files there, the landscape's own height
/// when the point is under it, else the point as given.
std::array<double, 3> player_landing(double x, double y, double z);

/// Whether a node town's spawn is placed on the floor under it like any other, the town's own ground among them
/// (`WorldGround::use_town_ground`), rather than kept at its height (`NodePlatforms::keeps`): its wildlife and bandits
/// (`aoc::world::town_wildlife`) where its spawn snaps to the ground (`population_lowers`) and the town's ground is
/// known under it. Kept, one 8 m over the ground stood there and walked there: the client puts it on the ground while
/// it stands, so it popped up into the air whenever it moved (Hecribba's raptors and plants, the pirates of Wildport,
/// Arisalon and Tangled Post).
bool onto_town_ground(const aoc::world::NpcPlacement& placement);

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
void ground_unopened(aoc::world::NpcCombatant& npc);

/// Whether a creature walks on a node town's own landscape, which neither
/// file has: a population creature whose spawn was kept for one
/// (`SpawnGround::platform`), anything else inside a platform town's
/// footprint (`node_platforms`). Such a creature is never put on a floor of the two
/// files first (`aoc::world::step_creature`): that floor would be the
/// main landscape under its town.
bool on_node_platform(const aoc::world::NpcCombatant& npc);

/// Whether a population creature's placement was stood by a table on a floor
/// neither file has, and is kept there (`NpcPlacement::platform_ground`: a
/// node town's own landscape, design/population-platform-ground.json; a
/// cave's own floor, design/population-cave-ground.json): its `spawn_ground`
/// is `platform_ground_spawn`'s. Where a pull or a given-up walk sets it down
/// is kept as asked too, never put on a floor of the two files
/// (`aoc::world::set_down_spawn`): that floor would be the landscape over
/// the cave, the hole's floor under the town.
bool platform_kept(const aoc::world::NpcCombatant& npc) const;

/// The structure collision is read a tile at a time, the first time a
/// query reaches one: a tile and its meshes take tens to a couple of
/// hundred milliseconds the first time (bench_creature_ai). Where every
/// player first stands -- each starting area's first start -- that is
/// done at start instead of on the combat thread when the first player
/// logs in: every spawn point within the open radius of it is placed on
/// its floor (`spawn_ground`), which reads what its first opens and fights
/// there will ask. Said in one line, with what the placing found so far.
void warm_ground_near_starts();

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
void settle_height(aoc::world::NpcCombatant& npc, aoc::world::NpcWalk& walk, double from_x, double from_y);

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
double gm_spawn_height_cm(const std::shared_ptr<const aoc::world::MonsterDefinition>& definition,
                          double x_cm, double y_cm, const std::array<double, 3>& from);

/// Where a GM's authored placement (`!event`, `!boss`) stands its
/// creature: as a population placement does (`aoc::world::place_spawn`,
/// `collision.enabled`), else the population's rest-height rule as before.
/// `own_body` (a world event's creature): room over its feet for its own
/// capsule's height, not only the navmesh agent's 144 cm
/// (`aoc::world::creature_body_agent`), so a tall one under an arch comes out
/// beside it; where that finds no floor, the agent's answer.
std::array<double, 3> gm_authored_spot(const std::shared_ptr<const aoc::world::MonsterDefinition>& definition,
                                       double x_cm, double y_cm, double z_cm, bool own_body = false);

/// Where a summoned mount stands for a rider: `aoc::world::mount_summon_spot` on the world's ground
/// (`collision.enabled`), else the point and the rider's own z. `rider_grounded` is `contender_floor`'s `on_floor_now`.
aoc::world::SpawnGround mount_spawn_spot(double x_cm, double y_cm, double rider_x_cm, double rider_y_cm,
                                         double rider_z_cm, bool rider_grounded = false);

/// A dismissed mount's height after a step of its run-off from (from x, y),
/// where it stood at `z_cm`, to (x, y): along the world's ground, its height
/// over the floor kept (`aoc::world::mount_run_off_z`, Round 18 bug 12). With
/// `collision.enabled` off, or on a node town's platform, whose landscape the
/// two files do not hold: `z_cm`, as before.
double mount_run_off_z(double from_x_cm, double from_y_cm, double x_cm, double y_cm, double z_cm);

/// Where a player arriving at `shrine` -- a respawn there, `!goto` -- is
/// put: `EmberspringSet::arrival`'s (x, y), held 3 to 5 m over the floor a
/// player stands on there -- retail's 3 m over the shrine's z is kept where
/// it already is (almost every shrine), and raised where it was under a
/// quay's or a terrace's floor or inside the landscape or a rock, wherever
/// the ground 2 m in front of a shrine is not the shrine's own height
/// (`aoc::world::grounded_arrival`, world/emberspring_ground.h;
/// docs/embersprings.md, "Arriving on the ground"). With
/// `collision.enabled` off, or nothing known there, the raw arrival.
std::array<double, 3> emberspring_arrival(const aoc::world::Emberspring& shrine);

/// Where a GM city/node teleport (`player.teleport` with `node`) lands: its settlement/harbour/outpost Emberspring
/// when one stands there, its harbour pier deck when it is a shrineless harbour, or refused for a zone with no point.
std::optional<aoc::world::NodeTeleportArrival> node_teleport_arrival(const aoc::world::CityNodeRecord& node);

/// The same for a corruption respawn (`IEmberspringSink::ground_arrival`,
/// docs/embersprings.md, "A corrupted player's respawn"): `raw`, the point
/// `kArrivalAboveCm` up, on the ground under it, with the point's own z
/// `anchor_z` where an Emberspring has its own.
std::array<double, 3> corruption_respawn_arrival(const std::array<double, 3>& raw, double anchor_z);
/// Picks a random dry wilderness respawn location for a corrupted player when
/// `config/balance.json` `corruption.wilderness_respawn_enabled` is true.
std::optional<aoc::world::CorruptionRespawnPoint> pick_corrupted_wilderness_respawn(
    const std::array<double, 3>& body, const std::function<uint32_t()>& roll);

/// The one grounding of a respawn's arrival (`aoc::world::grounded_arrival`)
/// both of the above share: `raw` is `kArrivalAboveCm` over `anchor_z`, the
/// height of what the player arrives at. With `collision.enabled` off it is
/// `raw`, not grounded.
aoc::world::ArrivalGround grounded_respawn_arrival(const std::array<double, 3>& raw, double anchor_z);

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
aoc::net::CharacterPosition rescue_login_position(const std::string& char_id,
                                                  const aoc::net::CharacterPosition& saved);

/// What the ground did with one step of a walk (`ground_walker_step`).
struct GroundOutcome {
    bool known = false;       // stepped over the floors (`collision.enabled`)
    bool obstructed = false;  // something stood in its straight way
    bool stuck = false;       // and it moved nowhere
    uint32_t mesh = 0;        // what stopped it, for a wall
    aoc::world::GroundStep::Stop stop = aoc::world::GroundStep::Stop::None;
    double vx = 0, vy = 0;    // the ground it covered, as a velocity, when obstructed
};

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
GroundOutcome ground_walker_step(aoc::world::NpcCombatant& npc, NpcWalker& walker, double dt);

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
bool ground_gives_up(aoc::world::NpcCombatant& npc, NpcWalker& walker, std::chrono::steady_clock::time_point now);

/// Snaps a stopped leash or walk-home walker onto its destination when its
/// walk ended off-destination (timed out while blocked on a cliff wall,
/// obstructed on the final stride, or on the wrong elevation tier).
void snap_return_walker_to_destination(aoc::world::NpcCombatant& npc, const NpcWalker& walker,
                                       std::string_view reason);

/// The words `!nudge` and `!walk` share. Numbers go to `numbers` in the
/// order given; anything else unknown is an error message.
static std::string parse_move_words(const ChatCommandInvocation& in, NpcMoveOptions& how,
                                    std::vector<double>& numbers);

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
bool opened_here(const ClientState& cs, const aoc::world::NpcCombatant& npc) const;

/// Whether a GM stood this creature up (`gm_spawn_book_`), rather than
/// the population or the roster -- a creature-class spawn standing in the
/// population as much as a queued one. Under `client_mu_`.
bool gm_spawn(const aoc::world::NpcCombatant& npc);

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
std::optional<std::string> take_gm_spawn_off(const std::string& id);

/// A GM's spawn that has left the world by any road but `take_gm_spawn_off`
/// (its corpse retired on its clock, `retire_population_corpse`): off the
/// book, and off every connection's `gm_spawned` and `last_spawned_monster`.
/// A second call, or one after a `!despawn`, finds nothing to do.
void forget_gm_spawn(const std::string& id);

/// `!despawn`: `take_gm_spawn_off`, and what only a `!despawn` adds. A bot's body is an ordinary GM spawn, so `!despawn` reaches
/// it: the bot goes off the roster with its body, as `!clear` does (`remove_spawn`); left there it would still be listed and
/// would refuse its own name to `!bot spawn`. Not done inside `take_gm_spawn_off`: `!bot look` takes bodies off while it walks
/// the roster, and `!clear` takes the roster entry off itself.
std::optional<std::string> despawn_gm_creature(const std::string& client_key, const std::string& id);

/// The creature a movement command acts on: the one this connection last
/// asked `!spawnmonster` for -- its position is known, it stands on the
/// GM's own ground and its channel is this connection's -- or else the
/// nearest living GM spawn opened here within 20 m. `how_found` says
/// which, or why there is none.
aoc::world::NpcCombatant* movement_subject(ClientState& cs, std::string& how_found);

/// The way a creature faces: what the last update said, else what its
/// placement opened it with (`home_of`) -- 180 for every GM spawn
/// (`spawn_for_gm`), the imported yaw for a population creature.
double npc_facing(const aoc::world::NpcCombatant& npc);

/// One movement update for `npc` at where the server now has it, to one
/// connection, on that connection's channel for it. Under `client_mu_`.
bool send_npc_movement(ClientState& cs, const std::string& client_key,
                       const aoc::world::NpcCombatant& npc, double yaw_deg, double vx, double vy,
                       const NpcMoveOptions& how, size_t* bits = nullptr);

/// A GM's move of `npc` (`!walk`, `!nudge`): to the GM's own connection, as
/// `send_npc_movement`, and the same update to every other connection that
/// watches it (`watching`) -- everyone it is open to, for a creature-class
/// spawn standing in the world; nobody else, for one opened on its spawner
/// alone. The GM's own send is what it answers, and what the command's
/// counts and rollback follow. Under `client_mu_`.
bool send_npc_movement_with_watchers(ClientState& cs, const std::string& key, const aoc::world::NpcCombatant& npc,
                                     double yaw_deg, double vx, double vy, const NpcMoveOptions& how,
                                     size_t* bits = nullptr);

/// The way a fight's walker faces: the way it walks, except a step back,
/// which walks straight away from the player it keeps facing.
static double walker_facing(const NpcWalker& walker);

/// Whether a creature is on the move, as its last movement update said
/// (`NpcCombatant::moving`, what `IsMoving(GetTarget())` reads:
/// `Rogue_Caltrops_Tick` bites only what walks through the field;
/// playtest 8ddb21fc).
void set_npc_moving(uint64_t actor, bool moving);

static std::string describe_move(const NpcMoveOptions& how);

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
NpcMoveOptions fight_update(bool reliable) const;

/// Every walk a GM started, one step each, by the time that really
/// passed since its last one. Under `client_mu_`, from the combat loop.
/// How often an ambient leg, a chase, a walk home and a leash walk are stepped (`tick_npc_movement`): an update period less
/// half a combat tick, so a 16 ms loop steps them every fourth pass (64 ms) and every update they send follows a step.
static constexpr auto kWalkStepEvery =
    std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(aoc::world::NpcWalk::kUpdatePeriod)) - kCombatTick / 2;

/// The ground steps the fight's and the strolls' walks took, by kind, said once a minute (`tick_npc_movement`): which walks
/// the movement part's time goes to, the number the next cut is chosen by (perf work, 2026-11-02).
struct StepCensus {
    static constexpr std::array<const char*, 7> kKinds{"ambient", "chase", "home", "leash", "lunge", "back", "push"};
    std::array<uint64_t, kKinds.size()> steps{};
    std::chrono::steady_clock::time_point since{};
    void count(const NpcWalker& w) {
        const bool kind[] = {w.ambient, w.chase, w.home, w.leash, w.lunge, w.back, w.push};
        for (size_t i = 0; i < kKinds.size(); ++i)
            if (kind[i]) {
                ++steps[i];
                return;
            }
    }
    void say_each_minute(std::chrono::steady_clock::time_point now, size_t walkers) {
        if (since == std::chrono::steady_clock::time_point{}) since = now;
        if (now - since < std::chrono::minutes(1)) return;
        std::string line;
        for (size_t i = 0; i < kKinds.size(); ++i) line += fmt::format("{}{} {}", i ? ", " : "", kKinds[i], steps[i]);
        spdlog::info("[Movement] ground steps in {:.0f} s: {}; {} walkers now", std::chrono::duration<double>(now - since).count(),
                     line, walkers);
        steps = {};
        since = now;
    }
};
StepCensus step_census_;

void tick_npc_movement();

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
float fight_walk_scale(NpcWalker& walker, const aoc::world::NpcCombatant& npc,
                       std::chrono::steady_clock::time_point now);

/// A walker for a walk the fight starts, from where `npc` stands toward
/// (`x_cm`, `y_cm`) at `speed_cm_s` for at most `seconds`, stopping
/// `stop_short_cm` short of it: sloping, so its height closes on `goal_z_cm`
/// in step with the ground it covers (`settle_height`), turned to face
/// where it is going, and clocked from now. The one place a chase, a
/// lunge, a walk home and a leash walk are started; the caller says which
/// of them it is, and puts the walker in `npc_walkers_`.
NpcWalker start_walker(const aoc::world::NpcCombatant& npc, double x_cm, double y_cm, double goal_z_cm,
                       double speed_cm_s, double seconds, double stop_short_cm);

/// The length (cm) of the way from (`from_x`, `from_y`) through `points`, which have `x` and `y`, leg by leg.
template <class Points>
static double path_length_cm(const Points& points, double from_x, double from_y) {
    double length = 0;
    for (const auto& point : points) {
        length += std::hypot(point.x - from_x, point.y - from_y);
        from_x = point.x;
        from_y = point.y;
    }
    return length;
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
void walk_to_place(const aoc::world::NpcCombatant& npc, double x_cm, double y_cm, double z_cm,
                   double speed_cm_s, double stop_short_cm, bool NpcWalker::*kind, const char* said,
                   std::optional<double> stop_yaw_deg = std::nullopt,
                   const std::vector<aoc::world::WalkPoint>& via = {});

/// The way back to a place along the creature's own footsteps, when
/// `leash_walk.along_footsteps` is on and it has any; nothing otherwise
/// (`walk_to_place`'s `via`). The footsteps it stands on are left out.
/// Spent once asked: a walk home that a new chase interrupts starts that
/// chase's footsteps afresh, so a later way back never retraces an older
/// fight's.
std::vector<aoc::world::WalkPoint> footsteps_back(const aoc::world::NpcCombatant& npc);

/// Stage 2 of "Creatures do not chase" (docs/open-defects.md): a creature
/// whose target is out of its reach goes after them, one walk aimed afresh
/// every tick at where the target stands, and stops `kChaseIntoReach` of
/// the way into its reach. Its height aims at the landscape's own ground
/// under the target plus the creature's own standing height
/// (`aoc::world::chase_goal_z_cm`, world/standing_height.h) -- never the
/// target's own reported z, which a jump, a mount or a rock can put
/// somewhere a swing does not actually land -- while the target stands
/// on the landscape, and at the floor the target stands on, off their
/// own z, when they do not (a town's floor, some 50 m over the ground
/// under it); it closes on it in step with the ground the chase itself
/// covers (`settle_height`). A GM spawn
/// opened on the target's connection chases, and so does a population
/// creature the target's connection has open; both are shown to every
/// connection that has them open (`send_npc_movement_to_watchers`), and a
/// population creature is opened wherever it now stands
/// (monster_population.inl). A roster NPC waits: whether a connection
/// opened it is not recorded. A GM's own `!walk` is left to finish; a
/// walk home turns into the chase. A target who said `!chase off` is not
/// chased, and a chase after them already under way stops where it is.
/// Under `client_mu_`, from the combat tick.
///
/// That is the chase with `grounding` off. On, the way and the height
/// are planned instead (`grounded_chase`, world/npc_ground_chase.h;
/// docs/creature-ai.md): it stays on floors somebody stood on, follows
/// the target's own trail round what they walked round, and stands where
/// no walked ground leads to them -- which the evade clock reads
/// (`ChaseOutcome::reachable`, npc_attacks.inl).
struct ChaseOutcome {
    bool reachable = true;   // the chase has a way to them
    bool standing = false;   // it stands where it is: turn it to face them
    bool held = false;       // nothing to count either way: `!chase off`
};
/// Where a chase stops and how fast it runs. The legacy chase stops
/// `kChaseIntoReach` of the way into one centre reach; a creature whose
/// StateTree plan fights it stops at its tree's own ArrivalDistance, edge
/// to edge (`arrival_edge_cm`, with both capsules' `radii_cm`;
/// `chase.tree_arrival`, world/npc_ground_chase.h `arrival_stop`), and
/// runs at MaxRunSpeed times its tree's SpeedMultiplierExpression
/// (`speed_multiplier`, `chase.tree_speed`; MoveToTarget's slot
/// protocol-ref, SEEN).
struct ChaseStop {
    double reach_cm = 0;
    std::optional<double> arrival_edge_cm;
    double radii_cm = 0;
    double speed_multiplier = 1.0;
};
/// How far from the target's centre, on its own floor, a chase stops.
static double chase_stop_cm(const ChaseStop& stop);
/// The words the chase line says it stops at.
static std::string describe_chase_stop(const ChaseStop& stop);
/// Where a creature its StateTree plan fights stops its chase, and how
/// fast it runs: its tree's own ArrivalDistance edge to edge
/// (`chase.tree_arrival`) at its tree's speed (`chase.tree_speed`), or the
/// legacy stop, 0.8 of the plan's reach from the centre -- the same stop
/// for its chase between swings (`fight_with_plan`) and through a swing
/// that walks on (npc_attacks.inl).
ChaseStop plan_chase_stop(const aoc::world::NpcCombatant& npc, const aoc::world::NpcCombatPlan& plan,
                          bool target_is_npc = false) const;
/// A new chase walker keeps pace with a target drawing away at its stop
/// rather than arriving and running again (`chase.follow`,
/// world/npc_walk.h `NpcWalk::follow`; review of hotfix 2, finding 2).
void follow_target(NpcWalker& walker) const;
/// Whether the ground lets a chase on to its target: not while its walker
/// is stuck against something, or has stalled sliding back and forth in a
/// corner (`ground_walker_step`, `collision.stuck_unreachable`). That is
/// retail's NavAbuse check -- a target its pathing cannot reach -- whose
/// clock leashes the creature after `evade.unreachable_seconds`
/// (docs/creature-ai.md, "Leash and reset").
bool ground_reachable(const NpcWalker& walker) const;
ChaseOutcome chase(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, const ChaseStop& stop);

/// Whether both ends of a chase stand on the landscape's own heights,
/// which then settle every step's height (`settle_height`): the creature
/// on the landscape where it stands, and the target's floor the ground
/// itself (`contender_floor`'s first case). The planner makes no
/// vertical test then.
bool landscape_between(const aoc::world::NpcCombatant& npc, double standing_cm,
                       const aoc::world::Contender& who);

/// The chase planned on known ground (world/npc_ground_chase.h): its
/// route becomes the walk's goal and the rest of its path, re-aimed every
/// tick; a plan that goes nowhere stands it where it is. `nav`, when the
/// navmesh planned the way (`nav_chase_plan`), is that plan instead.
ChaseOutcome grounded_chase(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                            const ChaseStop& stop, std::optional<aoc::world::ChasePlan> nav = std::nullopt);

/// A chase's last stop turned round its target, clear of the other creatures
/// fighting the same one (world/chase_separation.h, `chase.separation`,
/// #1492): the stand-in for retail's RVO avoidance. `npc_chasers_` lists
/// who chases whom, so a chase compares itself with its target's own
/// chasers alone; an entry whose creature is gone or fights somebody else
/// is dropped when read, and a creature's own with the rest of its AI
/// (`forget_creature_ai`).
void separate_chase_stop(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                         aoc::world::ChasePlan& plan);
std::unordered_map<std::string, std::vector<uint64_t>> npc_chasers_;
/// How far a turned stop's floor may lie from the stop's own: the Hall of
/// Judication's floors are about 250 cm apart, and a slope across a melee
/// circle rises well under this (chosen).
static constexpr double kChaseSeparationFloorCm = 100.0;

/// Why a chase goes nowhere, in words: for the line that says it stands,
/// and for the evade that follows (npc_attacks.inl, `evade`).
std::string chase_block_reason(const aoc::world::ChasePlan& plan, const aoc::world::Contender& who);

/// What a chase is doing, said once each time it changes: whether it
/// can reach them at all, and if not why, at once; a change between two
/// ways that both reach them at most once a second, so a creature
/// crossing `direct_cm` back and forth does not fill the log.
void say_chase_way(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                   const aoc::world::ChasePlan& plan, aoc::world::ChaseCursor& cursor);

/// The last plan's reason, for the evade's own line: the cursor keeps
/// what was said, and the gap is asked again here.
std::string last_chase_reason(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who);

/// One tick of a swing's own `AoCAnimNotifyState_VelocityToLocation`
/// window (docs/creature-lunges.md): starts a `lunge`-kind walker the
/// first tick the window is open and re-aims it at the struck target's
/// own live position every tick after, the way `chase` re-aims an
/// existing chase walker. Its goal height is a chase's own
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
void lunge(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
          const aoc::world::NpcLunge& window);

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
void send_npc_movement_to_watchers(const aoc::world::NpcCombatant& npc, double yaw_deg, double vx, double vy,
                                   const NpcMoveOptions& how);

/// Every connection and where it stood, for `send_npc_movement_to_watchers`: one flat walk instead of the table's
/// nodes on every update. Built again every 100 ms, and at once when a connection comes or goes (the table's size or
/// `erasures`), so a pointer here is never one the table let go of.
struct MoveViewer {
    ClientState* cs;
    const std::string* key;
    std::array<double, 3> at{};
    bool placed = false;
};
std::vector<MoveViewer> move_viewers_;
std::chrono::steady_clock::time_point move_viewers_due_{};
uint64_t move_viewers_erasures_ = 0;
size_t move_viewers_size_ = 0;
const std::vector<MoveViewer>& move_viewers();

/// A chase that has closed to reach ends where the creature stands, with
/// the one update at rest every walk ends on, so it does not slide on
/// through the swing the tick starts next -- and so does a walk home that
/// somebody has come back into reach of, and a lunge whose target is gone
/// or whose window a movement lock has stopped (`lunge`, above).
///
/// A parked chase (`park_chase`) is let go without a word: its stop went
/// out when it parked, and the yaw it has faced since is `face_target`'s,
/// which a second stop at the walk's own yaw would turn back.
void stop_chase(const aoc::world::NpcCombatant& npc);

/// A chase that has come as close as its plan goes, or has nowhere to
/// go, stands where it is with its walker kept (`chase.park_at_arrival`;
/// hotfix 2 stage 3 M2): one stop, sent the first time, and nothing more
/// while it stays parked -- the next tick's chase re-aims the same walker
/// (`aim_walk`) instead of starting a new one with a stop of its own. The
/// planner's stand branches come here (`grounded_chase`); a walker that
/// is not a chase -- a walk home, a lunge -- is stopped as before
/// (`stop_chase`), and so is every walker with the switch off.
void park_chase(const aoc::world::NpcCombatant& npc);

/// Any of the fight's walks ended where the creature stands, a step back
/// (`step_back`) as well: what a fight that is over does to whatever
/// walk it left running. `stop_chase` leaves a step back alone, because
/// it is asked right before every swing and the step back goes on
/// through the swing (playtest).
void stop_walk(const aoc::world::NpcCombatant& npc);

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
void face_target(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who,
                 std::chrono::steady_clock::time_point now, std::optional<double> rate_deg_s = std::nullopt);
/// The turn rate an option's swing turns its creature at, `elapsed_s`
/// after its Rotate To was entered (`chase.tree_turn_rate`; the caller's
/// clock is `NpcFight::turn_began`, which a swing starts unless it is a
/// follow-up whose edge `keeps_turn`): its own state's Rotate To speed
/// while that Rotate To still turns it (`aoc::world::state_turn_rate`: for
/// `turn_for_s` where the tree sets one, the whole swing otherwise), 0
/// where it has none or its time is up; the chase's own for a legacy
/// rotation (no option), or with the switch off.
double swing_turn_rate(const aoc::world::NpcPlanOption* option, double elapsed_s) const;
// One step of the yaw byte (`FRotator::SerializeCompressed`).
static constexpr double kFacingStepDeg = 360.0 / 256.0;
// At most this long counts toward one turn (two walk updates).
static constexpr double kTurnGapS = 2 * aoc::world::NpcWalk::kUpdatePeriod;
std::map<uint64_t, std::chrono::steady_clock::time_point> npc_turned_at_;   // `face_target`'s cadence
// `face_target`'s turn at a rate: when it was last asked, the yaw it left
// the creature at, and the yaw the client was last sent.
struct NpcTurn {
    std::chrono::steady_clock::time_point asked{};
    double left = 0, sent = 0;
    bool known = false;
};
std::map<uint64_t, NpcTurn> npc_turns_;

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
std::optional<aoc::world::NpcPlacement> home_of(const aoc::world::NpcCombatant& npc);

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
void walk_home(const aoc::world::NpcCombatant& npc);

/// How much of its run a creature walks home and leashes at: its tree's
/// own AoCSTT_Movement SpeedModifier (`leash_walk.tree_speed`: 1.0 for
/// 63,621 placements, the bear's 2.0, a few 3.0; protocol-ref's default
/// 1.0, SEEN), 1.0 for a creature with no plan, or -- the switch off --
/// the playtest brain's `leash_walk.legacy_speed_factor`, 1.5. A snare
/// and MoveSpeedMult still scale it step by step (`fight_walk_scale`).
double leash_walk_factor(const aoc::world::NpcCombatant& npc);

/// A walk home is over -- arrived, or nowhere to go: the way back is
/// spent, and with `heal.on_walk_home` a creature that holds no fight
/// any more is whole again (`restore_full_health`).
void arrive_home(const aoc::world::NpcCombatant& npc);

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
void walk_to_leash_point(const aoc::world::NpcCombatant& npc);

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
void arrive_at_leash_point(const aoc::world::NpcCombatant& npc);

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
void step_back(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who, double max_stand_off_cm);

/// A push carries the creature down its path (`aoc::combat::creature_push`):
/// the client never moves a creature from the push's crowd-control state,
/// so the server walks it there, over the ground, to every watcher, facing
/// the way it faced (docs/abilities.md, "Who moves a pushed creature"). It
/// takes the place of whatever walk it had; a chase starts afresh once it
/// has come to rest, and nothing but the ground or its death cuts it short.
/// A path that goes nowhere -- a push weaker than the braking -- starts
/// nothing. Under `client_mu_`, from the effect relay.
void push_creature(const aoc::world::NpcCombatant& npc, const aoc::combat::CreaturePush& push, std::string_view by);

/// The line a push's end logs: how far the creature really went, which the
/// ground may have cut short of its path.
void end_push(const aoc::world::NpcCombatant& npc, const NpcWalker& walker, std::string_view how);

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
void respawn_at_home(aoc::world::NpcCombatant& npc);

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
void teleport_struck(const ClientState& cs, const std::string& client_key, uint64_t actor,
                     uint64_t hit_record);

// ---- Walking out of combat (world/ambient_walk.h; docs/creature-ambient-walk.md) ----
//
// The rule is `AmbientWalkService`'s: waiting, a leg, waiting, with the waypoints round the placement. Here is the sink it
// asks and the world's edges to it. A population creature is registered when a connection opens it
// (`ambient_creature_opened`, monster_population.inl) -- never by a scan of the world's creatures -- and forgotten when no
// connection has it open any more, when it dies, or when it despawns. `tick_ambient_walks` sweeps only what is registered:
// none, no work. A leg is an `NpcWalker` of kind `ambient`, stepped and shown by the same tick as a chase; every other walk
// and every fight takes the creature from it (`AmbientWalkService::yield`), and it goes on when they are over.
//
// Off (`ambient_walk.enabled`, config/creature-ai.json) nothing here runs: no catalog is read and nothing is registered.

/// The sink the service asks, a thin adapter over the walkers.
struct AmbientSink final : aoc::world::IAmbientWalkSink {
    GameServer& server;
    explicit AmbientSink(GameServer& owner) : server(owner) {}
    std::optional<aoc::world::AmbientPoint> path_clear(uint64_t creature, const aoc::world::AmbientPoint& from,
                                                       const aoc::world::AmbientPoint& to,
                                                       const aoc::world::AmbientPlan& plan) override {
        return server.ambient_path_clear(creature, from, to, plan);
    }
    std::optional<aoc::world::AmbientPoint> standing(uint64_t creature) override {
        const auto* npc = server.npc_combat().find(creature);
        if (!npc) return std::nullopt;
        return server.ambient_standing(*npc);
    }
    void start_leg(uint64_t creature, const std::vector<aoc::world::AmbientPoint>& points, double speed_multiplier,
                   double arrival_cm, bool patrol) override {
        server.ambient_start_leg(creature, points, speed_multiplier, arrival_cm, patrol);
    }
    std::size_t cancel_leg(uint64_t creature) override { return server.ambient_cancel_leg(creature); }
    bool alive(uint64_t creature) override {
        const auto* npc = server.npc_combat().find(creature);
        return npc && npc->alive();
    }
    // Whether any connection has the creature open, up to half a second old (`npc_watched_lately`), or a patrolling
    // creature's route passes near a seated player (`patrol_route_active`): the sweep asks it of every registered
    // creature on every pass. Keeping a route-nearby patrol alive stops a patrol whose spawn or far leg lies past the
    // open/close radius from freezing permanently out of range of a farm.
    bool watched(uint64_t creature) override {
        const auto* npc = server.npc_combat().find(creature);
        return npc && (server.npc_watched_lately(*npc) || server.patrol_route_active(creature));
    }
    bool busy(uint64_t creature) override { return server.ambient_busy(creature); }
    bool has_leg(uint64_t creature) override { return server.npc_walkers_.count(creature) != 0; }
};
// "AMBIENT": the service mixes the creature's id into it, so this is only the server's.
static constexpr uint64_t kAmbientSeed = 0x414d4249454e54ULL;
static double ambient_now_s();
AmbientSink ambient_sink_{*this};
// The service builds a wander's route a few tries a sweep, not all at once (#46, E4); the steady clock is how it tells when
// the sweep's 4 ms are spent. Handed in: the service reads no clock of its own.
aoc::world::AmbientWalkService ambient_walk_{ambient_sink_, kAmbientSeed, aoc::world::AmbientClock(&ambient_now_s)};
std::optional<aoc::world::AmbientCatalog> ambient_catalog_;

/// design/population-ambient.json, read once when the first creature asks. A file that cannot be read is said once and
/// every placement stands (`AmbientCatalog::load` never throws).
const aoc::world::AmbientCatalog& ambient_catalog();

/// Whether anything but its stroll has the creature: a fight on its map, or a walk of any other kind (a chase, the walk
/// home, the leash, a GM's `!walk`).
bool ambient_busy(uint64_t actor);

/// Where the creature stands: x, y and the feet z (`npc.z` less the standing height, as the path check and the leg-open test take
/// them). The wander's first path check starts here, whatever the pivot its points are drawn from (#46, R3).
aoc::world::AmbientPoint ambient_standing(const aoc::world::NpcCombatant& npc);

/// A connection has opened a population creature (monster_population.inl): registered when its placement walks. A wander's
/// waypoints are built round the placement's spawn (`home_of`: the spawn on the ground, the pivot of retail's wander, SpawnLocation).
/// The plan holds the Wander multiplier; a leg walks at the class's run speed x it (`ambient_start_leg`), and the creature's
/// own MoveSpeedMult (1.05 + 0.1 x rank) is applied by the walker tick (`fight_walk_scale`), as for every walk. The creature's own
/// position (`ambient_standing`) goes in with it: a patrol's route starts from it (Closest is measured from there,
/// Patrol_108.c:166-191); a wander does not read it. A wander's waypoints are not built here: the sweep that
/// finds its first leg due builds them, a few tries a sweep, its first path check starting where `standing` says it is then
/// (#46, E4). Already registered, a second connection's open changes nothing. One that is in a fight starts yielded.
void ambient_creature_opened(const aoc::world::NpcCombatant& npc, const aoc::world::NpcPlacement& placement);

/// Where the leg from `from` to `to` ends for this creature as `plan` walks it, nullopt when it is blocked: the wander
/// generator's check of every waypoint (docs/creature-ambient-walk.md "Generation"). It walks the leg as the walker will
/// (`ambient_leg_walk`): the creature's own stride, the plan's arrival and the walker's time budget. The spot it returns (x, y,
/// feet z) is where the next check starts. The stride is the nominal one -- run speed x the plan's multiplier x MoveSpeedMult
/// x `NpcWalk::kUpdatePeriod`; a late pass of the walker steps longer, never shorter. A leg that has to be walked at no speed
/// is blocked, as `ambient_start_leg` would fail it. An unknown creature is clear, ending on the point.
std::optional<aoc::world::AmbientPoint> ambient_path_clear(uint64_t actor, const aoc::world::AmbientPoint& from,
                                                           const aoc::world::AmbientPoint& to,
                                                           const aoc::world::AmbientPlan& plan);

/// The creature's own MoveSpeedMult for the check's stride. A generation asks up to 120 checks of one creature in a row, and
/// reading the base builds the creature's whole stat sheet (the walker keeps it for the same reason, `NpcWalker::move_speed_base`:
/// 5 % of the combat thread when every step read it), so the last one read is remembered -- for the stat inputs it was read
/// for (`MoveSpeedMemo`), not the guid: a reroll puts a new class, level and rank under the same actor.
float ambient_check_move_speed(const aoc::world::NpcCombatant& npc);
aoc::world::MoveSpeedMemo ambient_check_speed_;

/// The leg from `from` to `to` walked at `pace` by `AmbientGroundCheck::walk` for this creature: the navmesh answers where it
/// covers both ends and has a floor under the creature there (`NavMesh::raycast`, seen from above); where it does not (no
/// navmesh, `navmesh.enabled` off, a region not read yet, an end off its tiles) the ground answers, a dry run of the straight
/// leg over the walker's own step (slide included) -- unless `ground_dry_run` is off, which leaves those cases clear at the
/// start's feet z (`ambient_nav_leg` asks only the navmesh). The start's feet are `from.z_cm`, else the creature's. The end
/// spot is where the creature would stand after the walk.
std::optional<aoc::world::AmbientPoint> ambient_leg_walk(const aoc::world::NpcCombatant& npc, const aoc::world::AmbientPoint& from,
                                                         const aoc::world::AmbientPoint& to,
                                                         const aoc::world::AmbientGroundCheck::Pace& pace, bool ground_dry_run);

/// Whether the first step of a leg to `target` gets anywhere on the ground: the step the walker takes one update period in,
/// judged as `ground_walker_step` judges a stuck one. A leg refused here sends nothing moving; run into the wall only at
/// its first tick it would send a moving update and then a stop (the first step has no time behind it and is never stuck).
bool ambient_leg_open(const aoc::world::NpcCombatant& npc, const aoc::world::AmbientPoint& target, double speed_cm_s);

/// A leg: a walker of kind `ambient` from where the creature stands through `points` (a wander's is one), at `speed_multiplier` x
/// the definition's MaxRunSpeed (the plan carries the multiplier only), stopping `arrival_cm` short of the last. The points
/// after the first are the walker's `path`: `step_walk_path` turns at a corner with no stop and no update of its own. Its
/// height is the ground's, step by step (`ground_walker_step`), not a goal's: a waypoint's z only picks the nav floor, never the walker's height. The sweep has yielded the
/// service to anything that has the creature before it starts a leg (`AmbientWalkService::sweep`), so no other walker stands here.
void ambient_start_leg(uint64_t actor, const std::vector<aoc::world::AmbientPoint>& points, double speed_multiplier,
                       double arrival_cm, bool patrol);

/// The service abandons a leg (a fight took the creature): its update at rest goes to the watchers and the walker goes. Only
/// an ambient walker: the fight's own is not the service's to cancel. Returns the points it had not reached, the one it was
/// walking to included (`walker.path` holds those behind it); 0 where there was no ambient walker.
std::size_t ambient_cancel_leg(uint64_t actor);

/// The world's tick over the registered creatures (`AmbientWalkService::sweep`): none registered, nothing is done.
/// Every `kAmbientSweepEvery`, not every pass: the sweep asks every registered creature whether it lives, is watched and is
/// busy, ~9 % of the combat thread at 50 players (perf on the live server, 2026-11-02). Nothing in it is urgent: a fight
/// takes its creature itself (`yield`), a death forgets it (`forget`), a leg's end comes from the walker (`leg_ended`).
/// The sweep only catches a fight that is over, a leg lost to a teleport and a creature nobody watches, and starts the
/// legs that are due, whose delays are seconds.
void tick_ambient_walks();
static constexpr auto kAmbientSweepEvery = std::chrono::milliseconds(100);
std::chrono::steady_clock::time_point ambient_sweep_due_{};

/// Spatial index of patrolling population creatures by their route polyline: keeps a patrol waking and walking while
/// any player stands within close-radius reach of its route, even when its spawn or current spot is outside view.
aoc::world::PatrolRouteIndex patrol_routes_;
std::unordered_set<uint64_t> active_patrol_routes_;
static constexpr auto kPatrolRouteScanEvery = std::chrono::milliseconds(500);
std::chrono::steady_clock::time_point patrol_route_scan_due_{};
void index_patrol_route(uint64_t actor, const aoc::world::NpcPlacement& placement);
void unindex_patrol_route(uint64_t actor);
bool patrol_route_active(uint64_t actor) const { return active_patrol_routes_.count(actor) != 0; }
void ambient_wake_patrol(aoc::world::NpcCombatant& npc, const aoc::world::NpcPlacement& placement);
void refresh_patrol_route_activity(std::chrono::steady_clock::time_point now);
