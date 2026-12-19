// Included inside GameServer. Population exists before connections; only its
// presentation belongs to a connection. Runtime access holds client_mu_.
// The offset from a population actor's own GUID to its reserved
// UInteractableComponent GUID (+22 is CollisionCylinder in this emitter's
// layout, below): where `NpcEmitter::mint` puts every creature's IC, a
// trader's, vendor's or starter NPC's and a hunting carcass's alike.
// `handle_hunting_interaction` (game_server_gathering.inl) reverses the same
// offset to recover the actor from an incoming 78's `interactable_object_id`.
static constexpr uint64_t kHuntingInteractableOffset = aoc::net::NpcEmitter::kInteractableOffset;
struct PopulationActor {
    aoc::world::NpcPlacement placement;
    aoc::net::NpcNetGuids guids;
    // The point it stands on (`placement.spawn_slot`, or "id:" and its id
    // where it has none or shares one) and the key its NetGUID block was
    // allocated under: "npc:<id>" at load, "npc:<point>#<n>" for the n-th
    // creature to stand up there after it (round 2, stage 4,
    // `stand_population_successor`), released when its corpse goes.
    std::string slot;
    std::string block_key;
};
std::map<uint64_t, PopulationActor> population_actors_;
// Round 2, stage 4 (`respawn.independent_of_corpse`; world/population_slots.h):
// which actor stands on each point, and which points wait for the creature
// that stands up after a death -- a new actor, its respawn time after the
// death, whatever its corpse is doing.
aoc::world::PopulationSlots population_slots_;
// A waiting point whose corpse went before its successor stood up: what the
// successor stands up from, the corpse's own placement having gone with it.
std::map<std::string, aoc::world::NpcPlacement> population_parked_;
// The points whose pending respawn is in world.population_respawns
// (population_respawn_store_): the ones whose respawn is
// aoc::world::respawn_is_kept. Their row goes when the successor stands.
std::set<std::string> population_respawns_kept_;
// The gates retail holds population points under (world/population_gates.h, design/population-gates.json,
// docs/population-gates.md): read with the population, judged at its load and every 30 s after
// (tick_population_gates) by the hour AOC_POPULATION_HOUR says until the server has a world clock, and by the
// node levels NodeLevelService holds. An actor whose gate is closed is let go of on every connection, not opened
// again and not alive to the AI or the respawns (NpcCombatant::gated); it stands again when the gate opens.
aoc::world::PopulationGates population_gates_;
// The node-level gates of the node layouts' own population (config/monsters/populations/node-layouts.json,
// design/node-layout-gates.json, design generator): read with that file, before it is merged,
// and taken into population_gates_ when those are read. Empty while the file is not stood.
aoc::world::PopulationGates node_layout_gates_;
// How much of the population stands by its node's level (config/population-density.json, world/population_density.h):
// thinned to its ceiling at the load, judged with the gates after. The node a slot's zone belongs to, by its slot key,
// asked once (nothing: no zone of a node there).
aoc::world::PopulationDensity population_density_;
std::unordered_map<std::string, std::optional<int64_t>> population_slot_nodes_;
std::unordered_set<uint64_t> population_gate_closed_;
// #1352: the slots a live world event stands its own creatures on, held out while it does (world/population_event_holds.h).
aoc::world::PopulationEventHolds population_event_holds_;
// #1908 + #1924: ordinary wilderness slots overlapping buildable freehold fences, held out only while that freehold is claimed.
aoc::freeholds::FreeholdMobClearance freehold_mob_clearance_;
size_t population_gate_redrawn_ = 0;   // creatures a gate pass turned into an open alternative of their slot, in all
std::chrono::steady_clock::time_point population_gates_next_{};
bool world_bosses_on_ = true;   // the live rate world_bosses as the last pass saw it (tick_world_boss_switch)
// What the last pass judged by, so a pass with the same hour, season and levels walks nothing.
double population_gates_hour_ = -1.0;
std::optional<aoc::world::Season> population_gates_season_;
std::map<int64_t, uint8_t> population_gates_levels_;
bool population_gates_levels_known_ = false;// What else could stand at each point, so a respawn can draw again instead of
// putting the same creature back forever.
std::map<std::string, std::vector<aoc::world::MonsterPopulation::Alternative>> population_alternatives_;
// The roll each of those points was drawn with at load: what keeps its kind, huntable or not, across respawns
// (`aoc::world::respawn_alternative`).
std::map<std::string, double> population_slot_rolls_;
// Not the load's seeded stream: that one is reproducible on purpose, and a
// respawn happening hours in is not part of what the seed decides.
std::mt19937 population_random_{static_cast<uint32_t>(aoc::util::random_seed64())};
// Creatures whose open threw, said once each until an attempt at one does
// not (`tick_monster_population`).
std::set<uint64_t> population_failed_opens_;
/// What the attached characters' component (net/npc/attached_character_service.h) asks of the server: the population
/// actors, the blueprint catalog, standing and retiring a creature, the gates, the combat board and the connections.
struct AttachedCharacterRelay final : aoc::net::IAttachedCharacterSink {
    GameServer& server;
    explicit AttachedCharacterRelay(GameServer& owner) : server(owner) {}
    const aoc::world::NpcPlacement* placement(uint64_t actor) const override;
    std::shared_ptr<const aoc::world::MonsterDefinition> blueprint(const std::string& class_name) override;
    aoc::net::StoodAttachedCharacter stand(aoc::world::NpcPlacement placement) override;
    void retire(uint64_t tree, const char* why) override;
    bool gate_closed(uint64_t actor) const override;
    void close_gate(uint64_t actor) override;
    void open_gate(uint64_t actor) override;
    void set_gated(uint64_t actor, bool gated) override;
    void let_go_everywhere(uint64_t actor) override;
    bool alive(uint64_t actor) const override;
    bool hates_viewer(uint64_t actor, const std::string& client_key) const override;
    std::string attachment_socket(uint64_t owner) const override;
    bool send_attachment(const std::string& client_key, uint64_t tree, uint64_t owner, const std::string& socket) override;
    std::array<double, 3> move_attached(uint64_t tree, double x, double y, double z, double yaw) override;
    void set_targetability(uint64_t tree, bool invulnerable, bool not_targetable) override;
    void broadcast_detached(uint64_t tree, double x, double y, double z, double yaw) override;
    void broadcast_reattached(uint64_t tree, uint64_t owner, const std::string& socket) override;
    bool send_planted(const std::string& client_key, uint64_t tree, double x, double y, double z, double yaw) override;
};
// An attached character (a shaman's totem tree) stood beside its owner. The tree is a population actor of its own; the
// component holds only the link, owner actor to tree actor and back.
AttachedCharacterRelay attached_character_relay_{*this};
aoc::net::AttachedCharacterService attached_characters_{attached_character_relay_};
/// Transitions Tumok into EnragePhase if his planted Totem Tree dies during TreePhase.
void notify_tumok_tree_died(uint64_t owner_actor, std::chrono::steady_clock::time_point now);
double population_radius_cm_ = 0;
double population_file_radius_cm_ = 0;   // world.json's own, which the world objects open within
/// How far another player's body, its pet and its zones are opened on a connection: the world objects' radius unless
/// AOC_PLAYER_RADIUS_CM asks for retail's own, its ReplicationGraph's PlayerNetRelevancyRadius of 110 m at the
/// Balanced tier (docs/world-partition-and-relevancy.md). Who sees whom grows with the square of the players in reach
/// (local load test, 2026-11-04: 117 ms a pass for 600 players in one place at 250 m).
double player_radius_cm() const;

/// AOC_RELEVANCY_TIERS (features/relevancy/data/relevancy_tiers.h): the radii stepped by the combat loop's load.
static bool relevancy_tiers_on();
aoc::relevancy::TierSwitch relevancy_tiers_;
double last_pass_ms_ = 0;   // the pass before this one, as `combat_loop` timed it
// The loop cycle before this one, pass start to pass start (net/connection/upkeep_cadence.h). Atomic: a connect
// sequencer on its own thread runs the upkeep that reads it when the inbound queue is off.
std::atomic<double> last_cycle_ms_{0};

/// The creatures' radius the tier sets, or the one the population was loaded with when it sets none.
double tiered_population_radius_cm() const;

/// The last pass's time into the switch, and a step's radii into force: at the start of a pass under `client_mu_`, so
/// every reader of the radii -- this pass's opens and closes, a chat command on the receive path -- sees one value.
void settle_relevancy_tier();
int population_opens_per_tick_ = 1, population_tick_ms_ = 500;
std::chrono::steady_clock::time_point population_next_tick_{};
bool population_initialized_ = false;
// Every population actor by where its placement stands, plus an O(1) actor ->
// entry hash table (`population_open_candidates`): placements do not move, so
// this is built once when the population stands up and updated incrementally
// via `population_grid_file`. Payloads point into `population_actors_`, whose
// std::map nodes never relocate.
aoc::world::PopulationRelevancyIndex population_index_;
std::vector<const void*> population_raw_candidates_;
std::vector<const std::pair<const uint64_t, PopulationActor>*> population_open_order_;
static uint64_t population_cell_key(int64_t cx, int64_t cy);
static uint64_t population_cell(double x, double y, double cell_cm);
struct PopulationPoint {
    double x_cm = 0, y_cm = 0, z_cm = 0;
};
// Where a population actor stands right now: its live combatant position when
// registered in `npc_combat_`, else its static spawn placement. Relevancy open
// and close checks use this so pulled or patrolling creatures stay visible to
// viewers near them even past the radius of their spawn point.
PopulationPoint population_position(uint64_t actor, const aoc::world::NpcPlacement& placement) const;
// Whether `population_position` is within `radius` of `at`, from the placement
// alone while the creature has not drifted (NpcCombatWorld::drifted: within
// kDriftCm of it) and the placement settles it either way; the live position
// is looked up only in the band between, or for a drifted one. The close
// pass's test: a lookup in the 79,000-creature map per open view and tick was
// most of its cost.
bool population_within(uint64_t actor, const aoc::world::NpcPlacement& placement,
                       const std::array<double, 3>& at, double radius) const;
// The population creatures `NpcCombatWorld::drifted` names, with their
// node-stable `population_actors_` entry pointer and live position, made once
// per `tick_monster_population` for every connection's
// `population_open_candidates` -- avoids repeated `population_actors_.find`
// lookups per player.
std::vector<std::pair<const std::pair<const uint64_t, PopulationActor>*, PopulationPoint>> population_drifted_;
/// Population actors with extended world-boss relevancy (`boss || world_boss_tuned || always_relevant`),
/// kept alongside `population_index_` so `population_open_candidates` visits them up to 350 m without
/// widening the spatial-grid query for ordinary creatures.
std::vector<const std::pair<const uint64_t, PopulationActor>*> population_always_relevant_;
void population_list_drifted();
// The creatures `tick_monster_population`'s open pass asks of one connection
// (`activity.near_players_only`): a superset of every one whose live position
// is within the open radius of where the player stands, and every one the
// connection has a view of already, in actor order (monster_population.cpp
// says how). Reads `population_drifted_`: `population_list_drifted` first.
void population_open_candidates(const ClientState& cs, std::vector<const std::pair<const uint64_t, PopulationActor>*>& out);
// Time of day is develop's one gate (population_gates_, design/population-gates.json).
// world.json active_hours is still parsed by the loader; it is not applied here.
// The branch's second time-of-day gate double-gated the same rows (legatum note 1756) and is not merged.
// Every "Hunting_" archetype the catalog has no entry for, logged once
// (docs/gathering-wire.md "Hunting carcass"). Kept across both the
// initial load and every reroll, since a species drawn hours in deserves the
// same one-line warning, not one per actor per reroll.
std::set<std::string> hunting_ic_missing_;

// Gives every placement of `population`, and every respawn alternative, the
// alignments its population record adds ahead of its class's
// (design/population-alignment-overrides.json, world/population_alignments.h):
// retail's PopulationInstance AlignmentOverridesIds, which the client adds to
// a spawned actor before its class's StartingAlignments (protocol-ref). What
// makes a quest giver's Goblin friendly or a Befallen Forge skeleton its
// forge's. Read on each call (595 records; the world load and the first
// `!event`/`!boss` are the only callers), so no state is shared between the
// population loader and the chat commands; a missing file leaves every
// creature its class's alignments only, as before.
void apply_spawn_alignments(aoc::world::MonsterPopulation& population, const char* what);

// The populations `!event` and `!boss` stand up, read on the first use of either and kept in `event_population_`: events.json
// with its spawns' alignments (`apply_spawn_alignments`) and the rare-spawn tag its spawn records give a creature
// (design/population-placements.json, docs/monster-population.md, "The rare-spawn tag"). The tag is marked and the creature
// not faced (`mark_rare_spawns`, not `apply`): an event keeps the yaw and the aggro radius its file was written with. A
// placements file that reads empty leaves nobody marked and is said so, and the command goes on.
void ensure_event_population();

// Stamps `placement` with this creature's own carcass-interaction ids,
// looked up by its population asset record id (`definition_guid`). A reroll draws its replacement placement
// from `population_alternatives_`, which never carries these ids (only
// `candidate.placements` does at load), so this runs again here rather than
// being trusted to survive the copy.
void stamp_hunting_ids(aoc::world::NpcPlacement& placement);

// The nine RiverlandsPoP curves (design/dynamic-level-curves.json), kept by
// this server's design library with its other catalogs
// (DesignLibrary::dynamic_levels): one table per server, never one for the
// process, so a second server in the process reads its own directory. A file
// that is missing or cannot be read is an empty table, said once: rows stay
// at the level they rolled, which is what develop did before the curves were
// exported.
const aoc::world::DynamicLevelTable& dynamic_level_table();

// Level = rolled base + curve(owning node's level). A row with no curve, or
// whose node levels are not loaded yet, is left as rolled. Idempotent: a
// second call reads level_base, so a node-level change replaces the offset.
void scale_population_level(aoc::world::NpcPlacement& placement);

// Startup stands the population before node levels are settled, so the first
// health and the combat board are at the rolled level. Once the levels are
// final, recompute both. No player is connected yet, so resetting health is
// not healing a wound.
void rescale_population_levels();

// An in-place respawn stands the same actor back up: a hunting carcass, a
// quest pawn, or any point while independent respawns are off. The successor
// path re-reads the curve (stand_population_successor); this is that read for
// the actor that does not get a successor. A node that ranked up since this
// actor last stood would otherwise reopen at the old offset. Hunting ravens
// are that path even when independent respawns are on. True when the level
// changed: a connection that has the actor open was shown the old level and
// offset, and the in-place respawn sends health and is_dead alone, so the
// caller drops the population views and the next tick opens it again.
bool refresh_population_level(uint64_t actor);

// One placement made a population actor: its health off the design data, its NetGUID block, its GUIDs and its
// carcass ids, and its open built once to check the wire profile. Throws for a placement that cannot stand (health
// or an allocation failing): the load refuses the whole population for it, a dev API spawn only itself. Its block
// key is "npc:<id>"; the load gives it its point (`slot`), a dev API spawn has none.
PopulationActor mint_population_actor(aoc::world::NpcPlacement placement);

// A minted actor on the combat board: its combatant, its zone and point of interest, its wire bindings.
void register_population_actor(uint64_t actor, const PopulationActor& entry);

/// A creature that stands where it is put, with no point of its own and no successor (a dev API creature, an item giver, a creature
/// a story quest's set stands): minted, kept in `population_actors_`, registered on the combat board and filed in the open pass's
/// grid at once (`population_grid_file`), so that none of them makes the next open pass build the whole grid again. Throws what
/// `mint_population_actor` throws; `retire_placed_creature` takes it off again.
const PopulationActor& stand_placed_creature(aoc::world::NpcPlacement placement);
// The three below, and `carried_owner_still_watched`, are heads over `attached_characters_`
// (net/npc/attached_character_service.h): the rules are the component's.
uint64_t stand_attached_character(uint64_t owner);
void detach_attached_character(uint64_t actor, const char* why);
void offer_carried_attachment(ClientState& cs, const std::string& client_key, uint64_t actor);
/// The owner's CharacterMesh0 export and the tree's AttachmentReplication on the tree's channel to one connection; false
/// when either did not go out (`AttachedCharacterRelay::send_attachment`).
bool send_carried_attachment(ClientState& cs, const std::string& client_key, uint64_t tree, uint64_t owner,
                             const std::string& socket);
/// Updates `bHideNameplate` and `bHideNameplateWhenTargeted` on a population actor's BaseCharacterInfo
/// (`guids.components[2]`) for one watching connection (carried vs planted Totem Tree).
void send_npc_nameplate(ClientState& cs, const std::string& client_key, uint64_t actor, bool hide);

bool initialize_monster_population();


bool npc_observed(const ClientState& cs, uint64_t actor) const;

// Lets every connection go of an actor's open view: closed on the wire where
// it was open, forgotten either way. A rerolled actor is a different
// creature in the same slot and nothing can change it in place, which is why
// this is its own function -- a harvested actor needs the same thing done to
// it without also being a reroll. Each connection's part, its corpse loot
// forgotten with it, is `let_go_of_population_view` (below).
void drop_population_views(uint64_t actor);

// Draws again for the point this actor stands on, and says whether the
// creature changed.
//
// A respawn used to put the same creature back at full health, which is right
// for a point with one candidate and wrong for the 24609 that have several: a
// Grim Harvester sits at eight percent among ordinary skeletons, and drawing
// once at load left it standing there for the life of the server. The source
// means roughly one spawn in twelve.
//
// When the draw lands on a different creature the actor cannot simply stand
// back up: it is a different class with a different body and name, so what
// every connection holds open has to be closed and let go. The population tick
// opens it again as whatever it now is.
// The draw itself, for `current`'s point, with nothing else done: the
// placement drawn -- dressed if it is a starting-area character, its health
// and its carcass ids its own -- when it is another creature (another class,
// or its class with another rare-spawn tag); nothing when the draw keeps the
// creature (`aoc::world::draw_keeps_creature`), the point has one candidate,
// the roll falls in the part of the point that stands empty, or the drawn
// class's health cannot be had. `starter` says which starting-area character
// it was dressed as.
// Shared by the in-place reroll below and a successor's stand-up (round 2,
// stage 4, `stand_population_successor`).
std::optional<aoc::world::NpcPlacement> draw_population_placement(const aoc::world::NpcPlacement& current,
                                                                  const aoc::world::StarterNpc** starter);

// An alternative of a slot, made ready to stand: dressed if it is a starting-area character, its health and its
// carcass ids its own. Nothing when its class's health cannot be had.
std::optional<aoc::world::NpcPlacement> dress_population_alternative(const aoc::world::NpcPlacement& drawn,
                                                                     const aoc::world::StarterNpc** starter);

bool reroll_population_actor(uint64_t actor);

// The actor becomes `placement`, another alternative of its slot, whole: what a reroll does once the draw is made,
// and what the gates do to a creature that closes while an open gated alternative of its slot is there
// (`redraw_population_actor`). `gate_driven` only quietens the log: a gate pass can do thousands at dusk.
bool stand_population_alternative(uint64_t actor, aoc::world::NpcPlacement placement,
                                  const aoc::world::StarterNpc* starter, bool gate_driven);

// One connection lets go of a population actor: closed when it was open,
// and its view dropped either way, so the tick opens it again as whatever it
// is now -- a rerolled creature's new class, a trader's new IC variant
// (`!tradeic`, trading.inl), a corpse taken away (mob_loot.inl).
// `drop_population_views` is this for every connection.
void let_go_of_population_view(ClientState& cs, const std::string& client_key, uint64_t actor);

// ── Round 2, stage 4: the respawn is a new actor ────────────────────────────
//
// Retail's respawn (SEEN, the Lance Feb 7 guard capture; world/population_slots.h)
// is a new actor at the point, opened like any first open on a channel of
// its own with a NetGUID block of its own, its respawn time after the death;
// the corpse is its own actor still, on its own channel, until its own clock
// closes it Destroyed. With `respawn.independent_of_corpse`, that: a death is
// noted on the point at once (`note_population_death`, every combat pass,
// whatever killed it); the successor stands up when the point's time comes
// (`stand_population_successor`); the corpse lies until its loot's clock is
// done (mob_loot.inl) and is then retired whole (`retire_population_corpse`).
// Off: the one actor per point stands back up in place once its corpse has
// gone, as before (the respawn loop in game_server.h).

/// Whether a population creature's point stands a new actor after its death.
/// Not a hunting carcass (untouchable; its harvest kills it and it stands
/// back up in place, its carcass IC reopened -- the carcass captures are too
/// short to show retail's), and not a quest pawn (its quest object is bound
/// to the actor at load, quest_objects.inl): both keep the in-place respawn.
static bool population_respawns_anew(const aoc::world::NpcPlacement& placement,
                                     const aoc::world::NpcCombatant& npc);
/// The same, by actor. A gate-closed actor is not alive (`NpcCombatant::gated`),
/// so a close is not a death and does not start a successor here.
bool population_respawns_anew(uint64_t actor) const;

/// One population actor into the open pass's grid, just after it went into
/// `population_actors_` (`in`), or out of it just before it leaves (the grid
/// holds pointers into the map). Filed where it is rather than the grid built
/// again: a successor and a corpse that goes each did that, a walk over every
/// population actor. A grid that does not match the map (not built yet, or a
/// change that came by some other way) is left for its next full build,
/// which `population_open_candidates` makes when the sizes disagree.
void population_grid_file(uint64_t actor, bool in);

/// The point's kept respawn row goes (world.population_respawns): its
/// successor stood, or it was due when the server loaded. A failure is only
/// logged; the row then stands the point up early at the next load, as no
/// row would.
void forget_population_respawn(const std::string& point);

/// A population creature's death, noted on its point: the point waits for
/// its successor from now, `respawn_seconds` (rolled at the death) after it;
/// the corpse never stands back up itself; and it has a corpse record, so
/// that its clock takes it away. False for anything that is not such a
/// death: not a population creature, not dead, a carcass or quest pawn, or no
/// longer its point's creature. A gate close is not a death.
bool note_population_death(uint64_t actor);

/// Every combat pass, before the respawn loop (game_server.h): the deaths
/// since the last pass noted on their points, then each point whose time has
/// come stands its successor up. The death journal is drained either way, so
/// it never grows with the switch off.
void tick_population_slots(std::chrono::steady_clock::time_point now);

/// The sites a talking or trading NPC is found by (its InteractableComponent's
/// ObjectId), moved from the creature that died to the one standing up in
/// its place: the same character keeps its trade, its stall and its
/// dialogue. A different class drawn there keeps none of
/// them, but its own dialogue where it is a starting-area character.
void move_population_sites(uint64_t old_interactable, const aoc::net::NpcNetGuids& guids, bool same_class,
                           const aoc::world::StarterNpc* drawn_starter, const aoc::world::NpcPlacement& placement);

/// The creature that stands up at `point` after its last one died: drawn
/// again for the point (`draw_population_placement`), minted on a NetGUID
/// block of its own ("npc:<point>#<n>"), registered whole and at full health
/// at its placement, and opened by the population tick like any first open,
/// on a channel of its own. The corpse is not touched: it lies until its own
/// clock (mob_loot.inl). Outside the point's hours of the day it waits on,
/// asked again every two seconds.
void stand_population_successor(const std::string& point, std::chrono::steady_clock::time_point now);

/// One connection lets go of a corpse that is retired for good: closed
/// Destroyed where anything of its open went out (retail's corpse close,
/// reason 0, pkt 2192), its channel back to the pool either way, its view and
/// what was kept for it forgotten. Unlike `let_go_of_population_view`, a
/// partial open's channel is let go too: the actor never comes back.
void retire_population_view(ClientState& cs, const std::string& client_key, uint64_t actor);

/// A population corpse whose clock is done (mob_loot.inl, `take_corpse_away`):
/// closed on every connection and taken out of the world whole -- its
/// combat state, its AI, its zone, its NetGUID block -- the way a GM's
/// `!despawn` takes a creature off (`take_gm_spawn_off`). Its point is not
/// touched, but where it still waits for its successor the corpse's
/// placement is kept for it.
void retire_population_corpse(uint64_t actor, const char* why);

/// A creature `stand_placed_creature` stood goes off the board for good: `retire_population_corpse`, and the gate's note on it let go.
void retire_placed_creature(uint64_t actor, const char* why);

/// The hour the gates are judged by: the world clock's when it is engaged (config/world-time.json, or a GM's global
/// `!time`; world_time.inl), else AOC_POPULATION_HOUR -- noon as shipped, so a server whose clients keep their own
/// clocks stands the day-only points and holds the night-only ones.
double population_hour();

/// The node levels the gates are judged by: the table once the store has answered, nothing before (a level gate
/// then lets its rows stand). `levels()` itself would load from the store, on the combat thread under client_mu_.
std::optional<std::map<int64_t, uint8_t>> population_gate_levels();

/// The clock and node levels the gates are judged by right now. A `World` borrows `levels`, so keep this in scope
/// while the `world()` it hands out is used.
struct PopulationGateNow {
    double hour;
    std::optional<std::map<int64_t, uint8_t>> levels;
    aoc::world::Season season;   // the world season (docs/seasons.md), whatever clock the hour comes from
    aoc::world::PopulationGates::World world() const { return {hour, levels ? &*levels : nullptr, season}; }
};
PopulationGateNow population_gate_now();

/// AOC_POPULATION_GATES_OFF unset (as shipped): the gates hold.
bool population_gates_enabled();

/// AOC_NODE_LAYOUT_POPULATION_OFF unset (as shipped): the node layouts' own population stands
/// (config/monsters/populations/node-layouts.json); 1 leaves it out, as before it was made.
bool node_layout_population_enabled();

/// The node whose zone of influence the slot stands in (`zone_node_at`, story_quests.inl), asked once per slot.
std::optional<int64_t> population_slot_node(const aoc::world::NpcPlacement& placement);

/// Whether the slot stands at its node's level under `world` (world/population_density.h); a level not known yet
/// stands the region's flat density. Not a gate: AOC_POPULATION_GATES_OFF does not open it. A creature with no point
/// of the population (a world event's, a quest set's, an item giver's, a GM's: no spawn slot) is not the density's.
bool population_density_open(const aoc::world::NpcPlacement& placement, const aoc::world::PopulationGates::World& world);

/// Whether the placement stands under the gates and the density now.
bool population_gate_open(const aoc::world::NpcPlacement& placement);

/// The slot rule (aoc::world::judge_slot, docs/population-gates.md) for a creature of `current`'s slot under the gates
/// now: the alternative it is redrawn to, dressed to stand, when its own is closed and another alternative of the slot
/// is open and itself gated; nothing when it is kept (open) or held (no such alternative).
std::optional<aoc::world::NpcPlacement> slot_rule_alternative(const aoc::world::NpcPlacement& current,
                                                              const aoc::world::StarterNpc** starter);

/// The slot rule applied to a standing actor: it becomes the open gated alternative of its slot, whole, if there is one.
bool redraw_population_actor(uint64_t actor);

/// Judges one actor's gate under `world`: closed, it is let go of on every connection, held out of the opens and
/// not alive to the AI or the respawns (NpcCombatant::gated); a creature caught mid-fight stands back at home,
/// whole, so it comes back as retail's respawn would. Open again, it is let back in. Counts what changed.
void judge_population_gate(uint64_t actor, const PopulationActor& entry, const aoc::world::PopulationGates::World& world,
                           bool enabled, size_t& closed, size_t& opened);

/// `judge_population_gate` under the gates of now, for one actor on its own (a reroll's or a successor's new creature).
void judge_population_gate(uint64_t actor, const PopulationActor& entry);

/// The same for every actor of population slot `slot` (its placement's spawn_slot): the one up, a corpse.
void judge_population_slot(const std::string& slot);

/// Judges every population actor's gate under the hour and the node levels of now. `force` walks them all
/// synchronously (startup, world-boss toggle, tests); a tick pass (`force == false`) evaluates gated/held actors in
/// bounded slices (`kPopulationGatesPerTick`) across combat ticks so hourly/node-level transitions never stall a
/// single tick. AOC_POPULATION_GATES_OFF=1 opens them all. `why` names the pass in the one line this logs when
/// anything changed.
void apply_population_gates(const char* why, bool force);
void on_freehold_ownership_changed(int64_t estate_id, bool owned);

static constexpr size_t kPopulationGatesPerTick = 512;
struct PendingPopulationGatePass {
    bool active = false;
    std::vector<uint64_t> actors;
    size_t cursor = 0;
    double hour = 0.0;
    aoc::world::Season season = aoc::world::Season::Spring;
    std::map<int64_t, uint8_t> levels_storage;
    bool levels_known = false;
    bool enabled = true;
    const char* why = "";
    size_t closed = 0;
    size_t opened = 0;
    size_t redrawn_before = 0;
};
PendingPopulationGatePass pending_gate_pass_;
std::unordered_set<uint64_t> population_gated_actors_;
bool population_gated_index_built_ = false;
void sync_population_gated_index(uint64_t actor, const std::string& placement_id);
void step_population_gates_pass();

/// Every 30 s: the hour moves on, and a node's level may have changed (`!nodelevel`, the level service). Also drains
/// an active sliced gate pass at `kPopulationGatesPerTick` actors per combat tick.
void tick_population_gates();

/// Judges every population actor once when the live rate world_bosses flips (see monster_population.cpp).
void tick_world_boss_switch();

/// Whether the creature `actor` has this connection's player, pet or mount on its hate map.
bool population_hates_viewer(uint64_t actor, const std::string& client_key) const;
bool carried_owner_still_watched(uint64_t actor, const ClientState& cs, const std::string& client_key) const;

void tick_monster_population();

// Direct hits and effect damage used to update only the caster. Population
// health/death belongs to the world; XP and hit confirmations still belong to
// the caster. Area damage already broadcasts through the guarded send methods.
// A GM spawn on the queue path (a bot's body, or any spawn on a server
// with no world population: `spawn_for_gm`) struck by a player bot,
// which watches nothing, used to be told to the bot alone and so to
// nobody: its bar goes to whoever watches it (its spawner, `watching`), and its fall too, which
// `queue_npc_death` tells only the one who struck it. A GM's creature-class
// spawn stands in the population and goes to everyone, below.
void publish_npc_health(ClientState& owner, const sockaddr_in& addr, const std::string& owner_key, uint64_t actor);
void queue_npc_death(ClientState& owner, uint64_t actor);

// The one line a death or a respawn leaves behind. Same shape as the load and
// unload lines so one reader handles all four.
void log_population_state(uint64_t actor, const char* what);

/// Whether a population actor's rest height may lower it onto the heights file's ground: a SnapToGround row's
/// (PopulationSnapping). Never a creature the dev API placed at a point (`dev-<n>`, game_server_dev_api.inl), which
/// stands on the floor it was placed on -- a bridge, a building's floor -- nor a GM's spawn (`gm-<n>`, `spawn_for_gm`),
/// whose height was chosen when it was placed and is never lowered (`lower` false there), nor one on its node town's
/// own landscape (`platform_ground`).
bool population_lowers(const aoc::world::NpcPlacement& placement);

/// (#968) Flags every placement whose spawn row is ExactLocation (design/population-snapping.json) so its open sends
/// InteractInfo's bExactLocationSpawn, as retail does. The client puts any NPC without it back on the ground itself:
/// ANPCCharacter's tick runs a floor snap while that flag is false (protocol-ref -> protocol-ref; set from
/// UNPCSecondaryInfo+0x238 at protocol-ref). The snap traces down from 2.5 half-heights over the body's middle
/// (protocol-ref), about 3 m over the feet, 10-120 s after the open. In a market that meets the stall canopy first, so
/// Mythbreak's merchants stood on the stall roofs. Respawn alternatives too, since a respawn opens the same way.
void apply_population_exact_location(aoc::world::MonsterPopulation& population);

// ---- Finding a creature class by name (!mob, !mobs, !spawnmonster list, the dev API's creature.spawn) ----------

/// Every class of the monster catalog, as the `!mob` search sees it, and what `typed` matched.
struct MobSearch {
    aoc::world::MobLookup lookup;
    std::vector<aoc::world::MobEntry> entries;
    std::vector<std::shared_ptr<const aoc::world::MonsterDefinition>> definitions;
};
MobSearch search_mobs(const std::string& typed);

/// The class `type` names: the catalog's own aliases first (`languid`, `Goblin_` names), then the search, which must
/// find exactly one. Nothing, with `refusal` saying why in `!mob`'s words, for none or several.
std::shared_ptr<const aoc::world::MonsterDefinition> find_mob_class(const std::string& type, std::string& refusal);

/// The population's slots on a typed node town's own landscape (design/population-platform-ground.json,
/// world/population_platform_ground.h): world.json's import stood them on the floor of the hole the client cuts in the
/// main landscape under the town, which it does not draw, and the node layouts' own stand at their spawner's point, some
/// under the town's ground. Only the bundled world's, once its files have joined (slots are unique across them);
/// AOC_POPULATION_PLATFORM_GROUND_OFF=1 leaves them there. Before the opens are built, so the first open stands on it.
void apply_population_platform_ground(aoc::world::MonsterPopulation& candidate);

/// Grounds street-level settlement citizens and guards (`LAYOUT_*`, `!town_wildlife`) onto their town's platform
/// landscape (`node_platforms().landscape`) and sends `bExactLocationSpawn` for every settlement citizen or guard
/// standing on the platform (#1037, #1018, #897): prevents street-undulation floats up to 90 cm, grounds the 14
/// `Node_Flat_A_L3_Temple` priests authored 1.20 m over the temple lawn, and keeps the client's 10-120 s 3 m-overhead
/// `SnapToGround` trace from lifting street NPCs onto trees, trellises, wicker fences, canopies or roof eaves.
void apply_settlement_layout_npc_ground(aoc::world::MonsterPopulation& candidate);

/// The population's slots on a cave's own floor (design/population-cave-ground.json, design generator;
/// docs/monster-population.md "On a cave's own floor"): the Ursine Caves' floor is a landscape of its own that neither
/// of the server's files has, so world.json's import stood 40 of its slots on what a trace from the sky meets -- the
/// hill, a mesh on it or a rock's top, 20-112 m over the cave -- and the server's placing lifts the one it left as
/// placed the same way. The table, in the platform table's shape (world/population_platform_ground.h), stands them on
/// their spawner's floor in the cave and marks them kept there (`NpcPlacement::platform_ground`). Only the bundled
/// world's; AOC_POPULATION_CAVE_GROUND_OFF=1 leaves them where world.json puts them.
void apply_population_cave_ground(aoc::world::MonsterPopulation& candidate);
