#pragma once
// Stage 2 of rare gatherable spawns, layer L5: the spawn worker and its
// game-thread applier. L1-L4 (world/foliage_cells.h, world/
// gatherable_spawn_index.h, world/gatherable_spawner.h, net/
// gatherable_actors.h) are pure/read-only or single-threaded; this layer is
// what runs them continuously without ever making the combat tick wait on
// the placement computation (or, later, the database -- L7).
//
// The split is a producer and a consumer either side of two small
// thread-safe queues, plus the read-only `GatherableSpawnIndex` both sides
// may read once it is built (immutable after `load()`/`use_index()`
// returns, so concurrent reads need no lock):
//
//   GatherableSpawnService (owns a std::jthread)       GatherableSpawnApplier
//   ------------------------------------------          -----------------------
//   loads the index, holds the 69 GatherableSpawner      drains SpawnChange,
//   objects (all sharing one occupancy set, world/        suppresses/restores
//   gatherable_spawner.h), the RNG, the per-(spawner,      foliage instances,
//   row) timers and the pending removal/replacement        materialises/
//   queues. step(now) is pure and test-callable; the        dematerialises
//   thread loop is only wait_until(next due or a            GatherableActors
//   queued message) -> step(now).                           nodes, answers
//                                                            !rares from its
//   report_harvest/reject/request_reroll (in) and             own standing
//   drain_changes (out) are the only things that                set.
//   cross threads, guarded by one mutex; spawners_,
//   the RNG and the timers are worker-thread-confined.
//
// GatherableSpawner::replace() already does exactly "erase the harvested
// node, then place one elsewhere while under quota" atomically
// (world/gatherable_spawner.h) -- the two-phase removal/replacement delay
// calls for runs replace() at its own replacement deadline, leaving the
// spawner's bookkeeping untouched at visible removal. Between the deadlines
// the harvested node stays in the spawner's
// `standing_` (so quota accounting still reserves its slot) while the
// *world* has already forgotten it (the foliage instance restored, the actor
// despawned) -- a `SpawnChange::Remove` fired straight from this file's own
// pending-removal queue, not from `replace()`. Its durable harvested row
// survives that Remove until replacement retires it, even across restarts.
// Replacement also removes the old visible node if its removal is later.
//
// A `reject` (the applier's own suppress attempt found the instance already
// Empty -- a real player got there first, or, before every GatherableSpawner
// of a service shared one occupancy set, a sibling spawner's own placement)
// is handled without a synchronous re-pick: `GatherableSpawner::block`
// erases the standing node and keeps the instance out of the shared pool
// until that row's own next `evaluate_row` releases it again, so a shared
// pool that is genuinely oversubscribed settles into a logged shortfall
// instead of an unbounded Add/reject cascade across ticks.
//
// Declarations only below: every non-trivial body lives in
// gatherable_spawns.cpp, built into the aoc_gathering static library
// (CMakeLists.txt) -- so a change to the worker's own logic recompiles that
// one library, not every TU that includes game_server.h. Only the plain-data
// nested types (no methods of their own) and single-expression accessors
// stay inline.
#include "net/character/character_position.h"
#include "world/gathering/gatherable_actor_pids.h"
#include "world/gathering/gatherable_spawner.h"
#include "world/gathering/gathering.h"
#include "world/gathering/gathering_tuning.h"
#include "world/monster_population.h"
#include "world/world_ground.h"
#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// ClientTable/ClientState (net/connection/client_state.h) are declared at
// global scope, the same way net/gatherable_actors.h's own IGatherableActorSink
// takes them -- GatherableSpawnApplier's own tick reads ClientState's
// members (phase, position_current) directly, so unlike a header that only
// ever holds these by pointer/reference, a forward declaration is not
// enough here; the include is real.
#include "net/connection/client_state.h"
#include "world/gathering/materialization_spatial_index.h"

namespace aoc::world {
// Forward-declared, not included: GatherableSpawnService::start/load below
// only ever take these by const reference and forward them straight into
// GatherableSpawnIndex::load -- GameServer's own DesignLibrary already owns
// one of each (design_library.h), and this header staying light is the same
// reason world/gatherable_spawn_index.h forward-declares them itself.
class FoliageCellCatalog;
class FoliageInstancePositionCatalog;
}  // namespace aoc::world

namespace aoc::storage::pg {
// Forward-declared, not included: layer L7's own persistence (storage/
// postgres/gatherable_spawn_store.h) is an optional dependency a database-
// less unit test never pulls in -- GatherableSpawnService only ever holds
// Database/GatherableSpawnStore behind a std::unique_ptr (complete only
// where the destructor and the store-using bodies are defined,
// gatherable_spawns.cpp) and only ever takes GatherableSpawnChanges/
// GatherableSpawnSnapshot by reference, the same reason
// FoliageCellCatalog/FoliageInstancePositionCatalog above are
// forward-declared rather than included.
class Database;
class IGatherableSpawnStore;
class GatherableSpawnStore;
struct GatherableSpawnChanges;
struct GatherableSpawnSnapshot;
}  // namespace aoc::storage::pg

namespace aoc::net {

// One placement crossing from the worker to the applier: what was added or
// removed, and everything the applier needs to act on it without a second
// lookup into the index (the plan: "instance ref (component names + uuid +
// key), xyz"). Every field is always filled, on both kinds -- a flat shape
// is simpler than a tagged union, and a Remove's own def/rarity/xyz cost
// nothing to carry and are useful for logging.
struct SpawnChange {
    enum class Kind { Add, Remove, Suppress };
    Kind kind = Kind::Add;
    // This service's own id, stable across a placement's life -- uint64_t
    // so a live world (~387 row timers, docs/gathering-wire.md "Stage 2:
    // the spawn worker") never wraps it: a uint32_t counter wraps in
    // about 5-6 h at the replacement rate a fully-subscribed world runs,
    // which would start overwriting still-live placements_/standing_
    // entries under the same id.
    uint64_t placement_id = 0;
    std::string spawner_name;
    uint64_t def_id = 0;
    std::string def_name;
    uint8_t rarity = 0;
    aoc::world::GatherableComponentRef component_ref;  // foliage_name/#, uuid_name/#
    int32_t instance_key = 0;                           // OriginalInstanceIndex within component_ref
    double x_cm = 0, y_cm = 0, z_cm = 0;
    // The instance's species leans a rare with the landscape (GatherableSpawnIndex::leans_with_ground,
    // world/gathering/ground_lean.h): its actor opens with its up axis on the landscape's normal, as retail's does.
    bool leans_with_ground = false;
    std::vector<aoc::world::GatherableSibling> siblings;
};

// What the applier needs from the rest of the world: the foliage suppress/
// restore this net layer owns (foliage_cells.inl), the three
// GatherableActors operations a spawner placement drives and the landscape's
// height and the floors a rare's lean is read from. Narrow on purpose,
// so a test's own Recorder can stand in for both without building a real
// GameServer or a real aoc::net::GatherableActors.
class IGatherableSpawnApplierSink {
public:
    virtual ~IGatherableSpawnApplierSink() = default;

    /// FoliageComponentState::suppress by ref+key (world/foliage_cells.h),
    /// through the net layer's own component index -- false the same way
    /// `suppress` itself refuses: the instance is already Empty (a real
    /// player harvested it first) or already suppressed.
    virtual bool suppress(const aoc::world::GatherableComponentRef& ref, int32_t key) = 0;
    /// FoliageComponentState::restore by ref+key -- false when the instance
    /// was not currently suppressed (should not happen for a ref this
    /// applier itself suppressed, but the sink is the authority).
    virtual bool restore(const aoc::world::GatherableComponentRef& ref, int32_t key) = 0;
    /// Releases a suppressed foliage instance after the rare/journeyman actor
    /// standing on it was harvested (#1915): transitions the underlying painted
    /// foliage instance into Empty + normal regrowth instead of snapping it
    /// straight back to full-grown Adult. Defaults to `restore` for test sinks
    /// that do not model regrowth.
    virtual bool release_harvested(const aoc::world::GatherableComponentRef& ref, int32_t key) {
        return restore(ref, key);
    }

    /// aoc::net::GatherableActors::spawn(def_id, rarity, x, y, z,
    /// no_inplace_respawn=true, rotation) -- the actor id, or 0 on refusal (an
    /// unresolvable def or one with no seeded PID; GatherableSpawnIndex only
    /// ever reads live Verra_World_Master spawner records, so this should
    /// not happen for a spawner-picked def, but spawn() is the authority).
    /// `rotation_pyr_deg` is the lean the actor opens with (pitch, yaw, roll
    /// in degrees), nothing for an upright one.
    virtual uint64_t spawn_node(uint64_t def_id, uint8_t rarity, double x_cm, double y_cm, double z_cm,
                                std::optional<std::array<double, 3>> rotation_pyr_deg) = 0;
    /// The landscape's height at (x, y) (world/terrain_heights.h TerrainHeights::ground), nothing where there is
    /// none: what a leaning rare's slope is read from (world/gathering/ground_lean.h).
    virtual std::optional<double> ground(double x_cm, double y_cm) = 0;
    /// Every floor on the vertical line at (x, y), the landscape's among them (world/world_ground.h
    /// WorldGround::floors): what the slope of a leaning rare off the landscape -- on a cliff, a rock mesh -- is
    /// read from (world/gathering/ground_lean.h floor_lean_pyr_deg).
    virtual std::vector<aoc::world::GroundFloor> floors(double x_cm, double y_cm) = 0;
    /// aoc::net::GatherableActors::despawn(actor_id, clients).
    virtual void despawn_node(uint64_t actor_id, ::ClientTable& clients) = 0;
    /// The actor ids aoc::net::GatherableActors::take_harvested() reported
    /// since the last call -- just the actor id, not the whole
    /// HarvestedSpawnerNode: the applier already knows this placement's own
    /// def/rarity/position from its own standing set.
    virtual std::vector<uint64_t> take_harvested_actor_ids() = 0;
};

// Layer L5's worker half. Owns the index, the per-spawner runtime state, the
// RNG and every timer; never touches ClientState, ClientTable,
// GatherableActors or foliage state -- only SpawnChange and the three
// inbound calls below cross to the applier.
//
// Non-copyable, non-movable: `spawners_` holds `GatherableSpawner` objects
// that keep a reference to `index_` and `shared_occupied_`, both members of
// this same object -- relocating a GatherableSpawnService would dangle
// them. `start()`/the real wiring holds this behind a `std::unique_ptr`
// (never relocated after construction); a test constructs it as an ordinary
// local and never moves it, the same rule test_gatherable_spawner.cpp
// already follows for a bare GatherableSpawner beside its own index.
class GatherableSpawnService {
public:
    /// `has_pid`/`timing_of` are the same kind of seam
    /// GatherableSpawner::evaluate_row's own `has_pid` parameter already is:
    /// the real wiring closes over GameServer's catalogs
    /// (gatherable_actor_pid_catalog(), gathering_catalog()), a test closes
    /// over a plain lambda, no design-data file needed either way.
    /// `quota_scale` is 1.0 for retail; `respawn_override_seconds` is
    /// AOC_GATHERABLE_RESPAWN_SECONDS (nullopt = unset), which replaces both
    /// of harvest_timing()'s own delays the way it already does for a GM
    /// node (gatherable_actors.h). `database_url`, when given, is layer L7's
    /// own persistence (docs/persistence.md): a dedicated `Database` this
    /// constructor opens for the store alone (never GameServer's shared
    /// pool, so a boot-sized save never competes with the lobby/character-
    /// save path for the same handful of connections) -- nullopt (the
    /// default) is exactly today's behaviour, no store, every test's own
    /// construction unaffected.
    GatherableSpawnService(std::function<bool(uint64_t)> has_pid,
                           std::function<aoc::world::GatherableActorDefTiming(uint64_t)> timing_of,
                           uint32_t rng_seed, double quota_scale, std::optional<double> respawn_override_seconds,
                           std::optional<std::string> database_url = std::nullopt,
                           aoc::storage::pg::IGatherableSpawnStore* injected_store = nullptr);

    GatherableSpawnService(const GatherableSpawnService&) = delete;
    GatherableSpawnService& operator=(const GatherableSpawnService&) = delete;
    GatherableSpawnService(GatherableSpawnService&&) = delete;
    GatherableSpawnService& operator=(GatherableSpawnService&&) = delete;

    ~GatherableSpawnService();

    /// Reads gatherable-spawners.json/gatherable-spawn-tags.json under
    /// `design_directory` plus the three already-loaded catalogs --
    /// world/gatherable_spawn_index.h's own `load`. `start()`'s own thread
    /// calls this, never the game thread; the catalogs are GameServer's own
    /// DesignLibrary entries (design_library.h), resolved once by the
    /// caller (initialize_gatherable_spawns) before this thread starts, and
    /// kept alive for GameServer's whole life -- safe to read by const
    /// reference from this thread for exactly the same reason `has_pid`/
    /// `timing_of` above already are.
    void load(const std::filesystem::path& design_directory, const aoc::world::GatheringCatalog& gathering_catalog,
              const aoc::world::FoliageCellCatalog& foliage_cells,
              const aoc::world::FoliageInstancePositionCatalog& foliage_instances);

    /// Installs an already-built index directly -- a test's own seam
    /// (GatherableSpawnIndex::build with a synthetic world), bypassing
    /// `load()`'s JSON reads entirely. Builds one GatherableSpawner per live
    /// spawner record, all sharing this service's own occupancy set.
    /// `interaction_of(def_id)`, when given, is a gatherable actor def's interaction id: the spawners of foliage kinds
    /// (no rarity-0 row) with a host in their own candidate pools are then left out of the index
    /// (GatherableSpawnIndex::drop_hosted_spawners; static rarity is dead since retail 0.18), the boot log says how many
    /// and which foliage kinds stay on the actor path. Empty (a test's seam) leaves every spawner in.
    void use_index(aoc::world::GatherableSpawnIndex index, const std::function<uint64_t(uint64_t)>& interaction_of = {});

    /// The node level rule (docs/gathering-wire.md "Node level and T2/T3
    /// spawns"): `bonus` is the tuning knob, `resource_tier_of` a
    /// gatherable actor def's tier (world::gatherable_def_resource_tier).
    /// Set once, before boot()/start(). Without it, or with the knob off,
    /// no node level reaches a spawner.
    void set_node_level_rule(aoc::world::NodeLevelSpawnBonus bonus, std::function<uint8_t(uint64_t)> resource_tier_of);
    /// How many of one kind a place holds (world/gathering/gathering_tuning.h
    /// "dynamic_gathering", docs/gathering-wire.md "A band per place by
    /// tier"). Set once, before use_index()/start(), after
    /// set_node_level_rule (the tier is its `resource_tier_of`); off without it.
    void set_dynamic_gathering(aoc::world::DynamicGathering rule) { dynamic_gathering_ = std::move(rule); }
    /// Whether the retail floor's nodes past the band are spread (world/gathering/dynamic_gathering.h "Retail floor"; on unless
    /// AOC_GATHER_FLOOR_SPREAD_OFF). Set before use_index()/start().
    void set_floor_spread(bool on) { floor_spread_ = on; }
    /// The zones the rule reads a level through
    /// (world/gathering/node_spawn_zones.h). `load()` reads the followed
    /// nodes' zones from the design directory; a test hands in its own.
    void use_node_zones(std::vector<aoc::world::NodeSpawnZone> zones);
    /// The nodes whose level the rule follows: the map's settlements
    /// (CityNodeCatalog::settlements_on_map). `load()` reads only their
    /// zones, so a harbour's, a start area's or the Open Ocean's level raises
    /// nothing. Set once, before start(). Without it `load()` reads no zone.
    void follow_settlements(std::vector<int64_t> nodes);
    /// The area map's painted ZOI, which `load()` hands the index to settle an instance standing in two ZOI boxes
    /// (GatherableSpawnIndex::load). Set once, before start(); without it overlapping boxes union their tags.
    void use_painted_zois(aoc::world::GatherableSpawnIndex::PaintedZoi painted) { painted_zoi_ = std::move(painted); }
    /// The levels the world starts with, before boot()/start(): what
    /// boot() places by, and what a restore takes its rows to have been
    /// rolled under, so no row is re-rolled for them.
    void seed_node_levels(std::map<int64_t, uint8_t> levels);

    /// Every row places its initial quota; each row's own first re-roll
    /// timer is staggered at a random point within its own first interval
    /// (the file header, world/gatherable_spawner.h's own header) so the
    /// 387 timers a live world has (measured locally, docs/gathering-wire.md
    /// "Stage 2: the spawn worker") do not all come due together. Callable
    /// directly by a test; `start()`'s own thread calls it once before
    /// looping.
    void boot(double now);

    /// One worker tick, pure and single-threaded: drains whatever
    /// report_harvest/reject/request_reroll queued since the last call,
    /// evaluates every (spawner, row) timer and pending removal/replacement
    /// due by `now`, and publishes every SpawnChange it produced for
    /// drain_changes() to pick up. Callable directly, repeatedly, by a test;
    /// the only thing that varies between a test and the real worker loop is
    /// who calls it and with what `now`.
    void step(double now);

    // ── Thread-safe inbound (game thread -> worker) ───────────────────────

    /// A spawner-placed node finished a harvest (its actor left
    /// GatherableActors::take_harvested()) -- schedules the removal and
    /// replacement delays. `now` is the caller's own clock reading (the
    /// same synchronized_seconds() every other gathering timer uses), not
    /// re-read here: the applier already has it for the same tick.
    void report_harvest(uint64_t placement_id, double now);
    /// The applier's own suppress() refused this placement (the instance
    /// was already Empty) -- blocks it (GatherableSpawner::block) rather
    /// than re-picking synchronously: a pool several spawners share can be
    /// genuinely oversubscribed, and an immediate re-pick against a pool a
    /// sibling spawner is drawing from at the same moment is how a shared
    /// pool used to bounce Add/reject forever instead of settling into a
    /// shortfall.
    void reject(uint64_t placement_id);
    /// !rares reroll: forces every (spawner, row) timer due now, regardless
    /// of how much of its own interval is left.
    void request_reroll();
    /// A node's level changed: the next step() re-rolls, at once, every row
    /// of a spawner whose placement the change reaches (a T2/T3 spawner
    /// with candidates in that node's zone), so the zone does not wait out
    /// a row's own 20-24 h timer to show it.
    void node_level_changed(int64_t node, uint8_t level);
    /// A GM's despawn (net/gathering/resource_controls.h): the placement goes
    /// now -- a Remove, its pending removal/replacement dropped -- and its
    /// instance stays out of the pool until its own row re-rolls
    /// (GatherableSpawner::block), so the row is one short until then rather
    /// than re-picking at once. Unknown ids are ignored.
    void request_despawn(uint64_t placement_id);
    /// A GM's respawn: a harvested placement's pending removal and
    /// replacement fall due now -- it goes, and a fresh one stands (if its
    /// row is still under quota) at once rather than after the def's own
    /// delays. A placement that is not harvested has nothing pending and is
    /// left alone.
    void request_respawn(uint64_t placement_id);

    // ── Thread-safe outbound (worker -> game thread) ──────────────────────

    /// Every SpawnChange produced since the last call. A test drives step()
    /// directly and reads this after each call; the real worker loop calls
    /// step() itself and the applier drains this on its own cadence
    /// (the combat tick).
    std::vector<SpawnChange> drain_changes();
    /// The sum of every (spawner, row)'s own last-rolled quota -- the
    /// "quota" half of !rares' own world summary line. A cheap, lock-
    /// protected read of what the last step()/boot() already computed and
    /// published, not a fresh walk of spawners_ (worker-thread-confined) --
    /// so this never blocks on or races the worker's own step().
    size_t quota_total() const;
    /// The soonest (spawner, row) re-roll timer, world-clock seconds, or
    /// nullopt before the first boot() has run. Same snapshot rule as
    /// quota_total().
    std::optional<double> next_reroll_at() const;

    // ── The real worker thread ─────────────────────────────────────────────

    /// Starts the worker: loads the index (unless a test already installed
    /// one via use_index()) and, on the thread itself, restores from the
    /// store when it holds rows (see `restore` below) or boots as today
    /// otherwise (a store that boots always saves what it produced, since
    /// boot()/step() write through the store whenever one is set -- "boot,
    /// then save" is not a separate step). Then loops wait_until(next due or
    /// a queued message) -> step(now). `clock` is
    /// the caller's own synchronized_seconds()-shaped clock, read fresh
    /// each iteration rather than assumed steady -- the same function every
    /// other gathering timer in this server is keyed to. The three catalogs
    /// are forwarded to `load()` unchanged -- see its own comment.
    void start(std::filesystem::path design_directory, const aoc::world::GatheringCatalog& gathering_catalog,
               const aoc::world::FoliageCellCatalog& foliage_cells,
               const aoc::world::FoliageInstancePositionCatalog& foliage_instances, std::function<double()> clock);

    /// Requests the worker to stop and joins it; a no-op if it was never
    /// started (or already stopped). Called explicitly by GameServer at
    /// shutdown, and by the destructor for a test that started one and
    /// forgot to.
    void stop();

private:
    struct RowTimer {
        size_t spawner_index = 0;
        uint8_t rarity = 0;
        double due_at = 0;
    };
    struct PendingRemoval {
        uint64_t placement_id = 0;
        double due_at = 0;
    };
    struct PendingReplacement {
        uint64_t placement_id = 0;  // durable tombstone, even after visible removal
        size_t spawner_index = 0;
        uint32_t instance_id = 0;
        double due_at = 0;
    };
    struct PlacementInfo {
        size_t spawner_index = 0;
        uint32_t instance_id = 0;
        uint8_t rarity = 0;
        uint64_t def_id = 0;
        bool harvested = false;  // the first report owns both absolute deadlines
        bool visible = true;     // false in the gap; still reserves its spawner slot
    };

    void run(std::stop_token stop);
    void persist(aoc::storage::pg::GatherableSpawnChanges changes);
    double next_wake_at() const;

    static std::string def_name_of(const aoc::world::GatherableSpawnerDef& def, uint64_t def_id);

    SpawnChange make_add(size_t spawner_index, const aoc::world::GatherableSpawnedNode& node);
    void forget_placement(uint64_t placement_id);
    // Visible removal only: emits once, retaining the harvested tombstone
    // and its spawner reservation until replacement.
    void hide_placement(uint64_t placement_id, std::vector<SpawnChange>& out);
    // Hides if still visible, then forgets. A hidden tombstone's durable
    // retirement is recorded explicitly by its replacement/GM despawn.
    void remove_placement(uint64_t placement_id, std::vector<SpawnChange>& out);
    // One row's own evaluation: evaluate_row() retires every one of its
    // currently-standing, not-harvested nodes and places a fresh quota
    // (world/gatherable_spawner.h's own file header -- one timer per
    // (spawner, rarity), a whole-row re-roll, not incremental top-up). Every
    // freed instance (translated back to its own placement_id via
    // placement_id_of_) becomes a Remove; every instance evaluate_row()
    // itself reports as newly placed becomes an Add -- both read straight
    // off evaluate_row()'s own out-vectors, never a before/after diff
    // against `standing()` (a pool no bigger than the row's own quota
    // reliably re-picks an instance its own Remove just freed, which a
    // diff-by-id would then wrongly read as "unchanged"). Returns
    // evaluate_row()'s own result unchanged, so a caller can roll a
    // shortfall up into one summary line per boot()/step() round rather
    // than logging each row on its own.
    aoc::world::GatherableEvaluationResult evaluate_and_emit(size_t spawner_index, uint8_t rarity,
                                                              std::vector<SpawnChange>& out, bool retire = true,
                                                              bool reroll_quota = true);
    // One `SpawnChange` for `placement_id`, `kind` -- shared by make_add
    // (Add, a placement just minted) and remove_placement (Remove, an
    // already-known one), the two field-for-field copies this used to be.
    SpawnChange build_change(SpawnChange::Kind kind, uint64_t placement_id, size_t spawner_index, uint32_t instance_id,
                             uint8_t rarity, uint64_t def_id) const;
    size_t compute_quota_total() const;
    void publish(std::vector<SpawnChange> produced);

    // Layer L7 (storage/postgres/gatherable_spawn_store.h), both a no-op
    // when store_ is null (every existing test's own construction, and any
    // real run without AOC_DATABASE_URL):
    //  - append_placement_changes reads `produced` (already fully built by
    //    the caller's own boot()/step()) once, translating every Add into a
    //    full GatherableSpawnPlacementRecord (looked up back into
    //    placements_, which make_add() already inserted by the time this
    //    runs) and a Remove into a bare placement_id only once its placement
    //    is forgotten (not a tombstone's visible removal). Suppress is
    //    world-only and never becomes an insert. One pass shared
    //    by boot() and step() rather than threading a second output
    //    parameter through evaluate_and_emit/make_add/remove_placement
    //    themselves;
    //  - a reject (step() alone; it never appends a SpawnChange, since the
    //    world never actually saw the placement it refuses) is added to
    //    `persisted.removed` directly at its own call site instead, as is an
    //    already-hidden tombstone's retirement: neither emits a world Remove.
    void append_placement_changes(const std::vector<SpawnChange>& produced,
                                  aoc::storage::pg::GatherableSpawnChanges& persisted) const;
    // Restores every row timer/quota and placement `snapshot` holds, in
    // place of boot(): the row timers, the quotas (GatherableSpawner::
    // set_quota), the placements back into each spawner's own standing set
    // and the shared occupancy set (GatherableSpawner::restore_standing),
    // placements_/placement_id_of_, the pending removal/replacement queues
    // (a harvested placement's own remove_at/replace_at) and
    // next_placement_id_ (one past the highest restored id, so a freshly
    // minted one never collides with a placement this call just restored).
    // A row whose spawner_id no longer names a live spawner, or a placement
    // whose spawner_id/component ref/key no longer resolves against this
    // run's own index (a design-data change, or a spawner use_index left out as
    // foliage-hosted), is dropped, deleted from the store and logged rather
    // than restored -- never invented. Any live (spawner, rarity) row absent
    // from `snapshot.rows` (e.g. a spawner added or re-enabled after an earlier
    // run pruned it) is booted after restored placements reserve their spots
    // and ids, then timer-scheduled, published and saved to the store.
    // Publishes an Add for every restored *non-harvested* placement (so the
    // applier re-suppresses its instance and, once a player is close enough,
    // materialises it). A harvested one publishes only Suppress, and only
    // before both deadlines: no actor. After visible removal it restores only
    // the tombstone/reservation and replacement timer, not another world Remove.
    void restore(const aoc::storage::pg::GatherableSpawnSnapshot& snapshot, double now);

    // level_by_instance_ and every following spawner's bias, rebuilt from
    // node_levels_. With `reroll_at`, every row of a spawner whose
    // placement this changes comes due then; returns how many did.
    size_t apply_node_levels(std::optional<double> reroll_at);
    // A spawner's resource tier: its first def's that resolves one through
    // resource_tier_of_; 0 without one.
    uint8_t tier_of(size_t spawner_index) const;

    // Worker-thread-confined: never touched by the game thread. Safe to
    // read without a lock from anywhere already running on the worker
    // thread (step(), run(), boot()); a test drives all of it from its own
    // single thread instead.
    aoc::world::GatherableSpawnIndex index_;
    aoc::world::GatherableSpawnIndex::PaintedZoi painted_zoi_;
    bool index_ready_ = false;  // set by use_index()/load(): start() skips its own load() when already true
    // The one occupancy set every GatherableSpawner below shares (injected
    // by reference at construction, world/gatherable_spawner.h) -- several
    // live spawners draw from the very same candidate pool, and a set
    // private to each one used to let two of them both claim the same
    // instance.
    std::set<uint32_t> shared_occupied_;
    std::vector<aoc::world::GatherableSpawner> spawners_;
    std::mt19937 rng_;
    double quota_scale_ = 1.0;
    std::optional<double> respawn_override_seconds_;
    std::function<bool(uint64_t)> has_pid_;
    std::function<aoc::world::GatherableActorDefTiming(uint64_t)> timing_of_;
    aoc::world::NodeLevelSpawnBonus node_level_bonus_;
    aoc::world::DynamicGathering dynamic_gathering_;
    // Every banded kind's name, tier and state (use_index); apply_node_levels gives them their live band and scales it by the node level.
    struct BandedKind {
        std::string name;  // `DynamicGathering::kind_of`: what a gather_band override names
        uint8_t tier;
        std::shared_ptr<aoc::world::DynamicGatheringKind> state;
    };
    std::vector<BandedKind> kinds_;
    // What the kinds' bands were last set under (apply_node_levels): the five gather_band_t<n> factors and the generation of the operator's
    // gather_band overrides (features/live_rates/data/gather_band_overrides.h). step() applies again when either moved.
    std::array<double, 5> band_factors_{1.0, 1.0, 1.0, 1.0, 1.0};
    bool retail_floor_ = true;  // the gather_retail_floor switch the kinds were last given (apply_node_levels)
    bool floor_spread_ = true;  // set_floor_spread, handed to every kind by use_index
    uint64_t band_generation_ = 0;
    static std::array<double, 5> read_band_factors();
    // The vacated spot block's clock and live factors (gather_vacated_radius, gather_vacated_time), handed to every kind at the start of each
    // boot() and step(); returns what the kinds counted since the last call: candidate checks the block refused, and placements that
    // stood on a blocked spot because nothing else was free (the soft block's fallback). The step's log lines report them.
    struct VacatedCounts {
        uint64_t refused = 0;
        uint64_t fell_back = 0;
    };
    VacatedCounts tick_vacated(double now);
    // Banded spawners a node level change or gather_spacing drop reached (apply_node_levels), topped up by the same step.
    // Node level changes re-roll quotas (`reroll_quota=true`); gather_spacing drops scale existing quotas deterministically
    // by `fill_ratio` without re-rolling RNG so 60s EMA drift never ratchets rare/legendary rows upward.
    struct TopUp {
        size_t spawner = 0;
        bool keep_higher = false;
        bool reroll_quota = true;
        double fill_ratio = 1.0;
    };
    std::vector<TopUp> top_up_;
    double reshuffle_ = 1.0;  // the `gather_reshuffle` factor the running row timers were set under (step rescales them on a change)
    double spacing_live_ = 1.0;  // the `gather_spacing` factor the kinds' rooms were last counted under (apply_node_levels)
    std::function<uint8_t(uint64_t)> resource_tier_of_;
    std::set<int64_t> level_nodes_;
    std::vector<aoc::world::NodeSpawnZone> node_zones_;
    std::map<int64_t, uint8_t> node_levels_;
    // What every spawner's GatherablePlacementBias points at: assigned in
    // place, never moved, for as long as spawners_ lives.
    std::vector<uint8_t> level_by_instance_;
    std::vector<RowTimer> row_timers_;
    std::vector<PendingRemoval> pending_removals_;
    std::vector<PendingReplacement> pending_replacements_;
    std::map<uint64_t, PlacementInfo> placements_;
    std::map<std::pair<size_t, uint32_t>, uint64_t> placement_id_of_;  // (spawner_index, instance_id) -> placement_id
    uint64_t next_placement_id_ = 1;
    // Layer L7: the owned store has its own pool when database_url is set;
    // tests may inject a store instead. Writes stay on the worker thread.
    // Failed transactional batches remain in order until a later step retries
    // them, including a boot batch whose first write failed.
    std::unique_ptr<aoc::storage::pg::Database> store_database_;
    std::unique_ptr<aoc::storage::pg::GatherableSpawnStore> owned_store_;
    aoc::storage::pg::IGatherableSpawnStore* store_ = nullptr;
    std::deque<std::unique_ptr<aoc::storage::pg::GatherableSpawnChanges>> pending_persistence_;

    // Cross-thread: guarded by mu_.
    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<std::pair<uint64_t, double>> pending_harvest_reports_;
    std::vector<uint64_t> pending_rejects_;
    std::vector<std::pair<int64_t, uint8_t>> pending_node_levels_;  // (node, new level), in order
    std::vector<uint64_t> pending_despawns_;
    std::vector<uint64_t> pending_respawns_;
    bool reroll_requested_ = false;
    std::vector<SpawnChange> pending_changes_;
    size_t quota_total_ = 0;
    std::optional<double> next_reroll_at_;

    std::function<double()> clock_;
    std::jthread thread_;
};

// Layer L5's game-thread half: applies what the worker decided to the live
// world (foliage suppression, GatherableActors materialisation) and answers
// !rares from its own standing set. Called from combat_loop under
// client_mu_, before tick_foliage_cells()/tick_gatherable_actors() -- so a
// suppression this tick's Add just applied and the rare's own first open
// land in the same tick.
class GatherableSpawnApplier {
public:
    GatherableSpawnApplier(GatherableSpawnService& worker, IGatherableSpawnApplierSink& sink,
                           double visibility_radius_cm);

    /// Whether a rare on a Basalt or Granite rock opens leaning with the landscape (SpawnChange::leans_with_ground,
    /// docs/gathering-wire.md "A rare on a rock leans with the ground"); on by default, off with
    /// AOC_GATHERABLE_GROUND_TILT_OFF. Off, every rare opens upright as before.
    void set_lean_with_ground(bool on) {
        if (lean_with_ground_ == on) return;
        lean_with_ground_ = on;
        for (auto& [_, s] : standing_) { s.lean_computed = false; s.cached_lean.reset(); }
    }
    /// Whether such a rare whose rock stands off the landscape, on a cliff's or a rock mesh's floor, leans with that
    /// floor (world/gathering/ground_lean.h floor_lean_pyr_deg); on by default, off with
    /// AOC_GATHERABLE_FLOOR_TILT_OFF. Off, it opens upright as before; the landscape's lean is unchanged.
    void set_lean_with_floors(bool on) {
        if (lean_with_floors_ == on) return;
        lean_with_floors_ = on;
        for (auto& [_, s] : standing_) { s.lean_computed = false; s.cached_lean.reset(); }
    }
    /// Caps how many placements `update_materialization` spawns in a single pass so player teleports/rides spread
    /// terrain/BVH lean probes across ticks instead of stalling one combat pass. 0 = unlimited.
    void set_max_materializations_per_pass(size_t max_per_pass) { max_materializations_per_pass_ = max_per_pass; }

    /// `population_tick_ms` gates materialisation/dematerialisation only
    /// (the same population_tick_ms_ cadence GatherableActors::tick and
    /// tick_foliage_cells already run on, passed in here rather than a
    /// literal) -- applying what the worker decided (suppress/restore) and
    /// draining a harvest stay per-tick regardless, both far cheaper than a
    /// scan of the whole standing set.
    void tick(::ClientTable& clients, double now_seconds, int population_tick_ms);

    // ── !rares ──────────────────────────────────────────────────────────

    struct NearbyPlacement {
        uint64_t placement_id = 0;
        std::string def_name;
        std::string spawner_name;
        uint8_t rarity = 0;
        double x_cm = 0, y_cm = 0, z_cm = 0;
        double distance_cm = 0;
        bool harvested = false;
        bool materialized = false;
        uint64_t actor_id = 0;  // its GatherableActors node while materialized, else 0
    };
    /// The n standing placements nearest (x_cm, y_cm), nearest first,
    /// filtered by `filter` against def and spawner name (case-
    /// insensitive substring, both names -- empty matches everything).
    /// Answered entirely from `standing_`, never from the worker.
    std::vector<NearbyPlacement> nearest(double x_cm, double y_cm, size_t n, const std::string& filter) const;
    /// The world position of a still-standing placement, for `!rares tp` --
    /// nullopt when it is no longer standing (harvested-and-removed, or the
    /// list is simply stale).
    std::optional<std::array<double, 3>> position_of(uint64_t placement_id) const;
    // -- GM node controls (net/gathering/resource_controls.h) --

    /// Every standing placement within radius_cm of (x_cm, y_cm), 2D, any
    /// order; a negative radius is the whole world.
    std::vector<NearbyPlacement> within(double x_cm, double y_cm, double radius_cm) const;
    /// One standing placement, or nothing when it no longer stands.
    std::optional<NearbyPlacement> find(uint64_t placement_id) const;
    /// Marks a standing, not-materialized placement harvested and reports it
    /// to the worker, the way a harvested actor's own take_harvested entry
    /// does. False for one that is unknown, already harvested or
    /// materialized -- a materialized one is gathered through its actor
    /// (GatherableActors::mark_gathered), whose take_harvested entry then
    /// comes back here as a real harvest would.
    bool mark_harvested(uint64_t placement_id, double now_seconds);
    struct WorldTotals {
        size_t standing = 0;
        size_t quota = 0;
        std::optional<double> next_reroll_at_seconds;
    };
    WorldTotals world_totals() const { return {standing_.size(), worker_.quota_total(), worker_.next_reroll_at()}; }

private:
    struct Standing {
        uint64_t def_id = 0;
        std::string def_name;
        std::string spawner_name;
        uint8_t rarity = 0;
        double x_cm = 0, y_cm = 0, z_cm = 0;
        bool materialized = false;
        bool harvested = false;
        uint64_t actor_id = 0;  // valid only while materialized
        bool leans_with_ground = false;  // SpawnChange::leans_with_ground
        bool lean_computed = false;      // cached `host_lean_pyr_deg` across re-materializations
        std::optional<std::array<double, 3>> cached_lean;
    };

    void apply_changes(::ClientTable& clients);
    // Materialises a standing, not-yet-harvested placement once a player
    // comes within visibility_radius_cm_ of it, and dematerialises it again
    // once every player has walked past 1.25x that (MonsterPopulation::
    // kCloseRadiusScale -- the same wider close-than-open radius
    // GatherableActors/foliage cells already use, so a player standing
    // right on the boundary does not open and close it every tick).
    // Dematerialisation is scoped to actor_to_placement_ (what is actually
    // materialized -- tens of rares even at world scale, not the ~83k
    // standing set); materialisation is a grid query per connected player
    // over standing_grid_ (cell_of/nearby_standing below), not a scan of
    // every standing placement for every player.
    void update_materialization(::ClientTable& clients);
    // Maps a harvested actor back to its own placement id and reports it to
    // the worker. ponytail: the placement stays materialized and marked
    // harvested here, not re-opened or re-despawned by
    // update_materialization above, until the worker's own scheduled Remove
    // arrives -- aoc::net::GatherableActors itself already keeps the node
    // gathered/closed to new viewers in the meantime, so there is nothing
    // for a re-materialisation to show; picking a *different* def on the
    // same spot before the Remove is not attempted.
    void harvest_scan(double now_seconds);

    // One standing placement as `nearest`/`within`/`find` hand it out.
    static NearbyPlacement view_of(uint64_t placement_id, const Standing& s, double from_x_cm, double from_y_cm);

    // standing_grid_'s own packed cell key for (x_cm, y_cm) -- cells sized
    // to visibility_radius_cm_ itself (the only radius this grid is ever
    // queried at), so a query never spans more than a small, fixed block of
    // cells regardless of how large the standing set grows.
    static uint64_t pack_cell(int32_t bx, int32_t by) {
        return (static_cast<uint64_t>(static_cast<uint32_t>(bx)) << 32) | static_cast<uint32_t>(by);
    }
    uint64_t cell_key(double x_cm, double y_cm) const;
    // Every standing placement within radius_cm of (x_cm, y_cm), 2D only,
    // via standing_grid_ -- exact-distance-filtered rather than just the
    // covering cells, the same shape GatherableSpawnIndex::nearby (world/
    // gatherable_spawn_index.h) already uses over the static instance set.
    std::vector<uint64_t> nearby_standing(double x_cm, double y_cm, double radius_cm) const;

    GatherableSpawnService& worker_;
    IGatherableSpawnApplierSink& sink_;
    double visibility_radius_cm_ = 0;
    bool lean_with_ground_ = true;                      // set_lean_with_ground
    bool lean_with_floors_ = true;                      // set_lean_with_floors
    size_t max_materializations_per_pass_ = 32;         // per-pass spawn cap to bound combat-tick stalls
    std::map<uint64_t, Standing> standing_;             // placement_id -> info (node-stable pointers)
    struct MaterializedRef {
        uint64_t placement_id = 0;
        Standing* standing = nullptr;
    };
    std::map<uint64_t, MaterializedRef> actor_to_placement_;   // materialized actor -> (placement_id, Standing*)
    // cell -> the placements in it, each with where it stands, a cache-local
    // `available` flag (`!materialized && !harvested`), and a node-stable
    // pointer into `standing_`: `update_materialization` skips materialized or
    // harvested entries directly in the contiguous bucket without chasing
    // scattered `standing_` map nodes.
    struct GridEntry {
        uint64_t placement_id = 0;
        double x_cm = 0, y_cm = 0;
        Standing* standing = nullptr;
        bool available = true;
    };
    void set_grid_available(double x_cm, double y_cm, uint64_t placement_id, bool available);
    std::unordered_map<uint64_t, std::vector<GridEntry>> standing_grid_;
    aoc::world::PlayerProximityGrid proximity_grid_;
    double next_materialization_tick_ = 0.0;            // world-clock seconds; population_tick_ms cadence
};

// ── Real-use construction ───────────────────────────────────────────────
// GameServer's own wiring (game_server.h) is a nested IGatherableSpawnApplierSink
// relay plus one call to GatherableSpawnRuntime's own constructor below; the
// has_pid/timing_of lookups a real service needs live in the .cpp, not
// exposed as their own factory -- one construction path, not a service
// factory plus a runtime factory plus the runtime's own constructor.

/// Both halves of layer L5 as one unit, so a host (GameServer) needs only
/// one member of this type: the service (and its worker thread) plus the
/// applier that drains it each tick. start()/stop()/tick() forward
/// directly; applier()/service() are read access for a GM command (!rares).
class GatherableSpawnRuntime {
public:
    /// Builds the service (the has_pid/timing_of closures read the given
    /// catalogs, so no def, species or spawner is named here -- the same
    /// two lookups serve every one of the 69 live spawners alike) and
    /// wraps it with `sink` and `visibility_radius_cm` into one owned unit.
    /// `tuning.rare_spawn_quota_scale` (world/gathering_tuning.h,
    /// config/gathering-tuning.json) replaces retail's 1.0 outright when
    /// enabled, 0.0 (no rares) included; `respawn_override_seconds` is
    /// AOC_GATHERABLE_RESPAWN_SECONDS (nullopt = unset), read by the caller
    /// (config/dev_settings.h is a net/config-layer concern, not this
    /// world-facing constructor's). `database_url`, forwarded straight into
    /// GatherableSpawnService's own constructor (layer L7,
    /// docs/persistence.md) -- nullopt (the default) is exactly today's
    /// behaviour, no store. `certification_tier` is LevelingCatalog::tier_of,
    /// what `tuning.node_level_spawn_bonus` reads a gatherable's resource
    /// tier through (GatherableSpawnService::set_node_level_rule); without
    /// it no tier resolves and no node level reaches a spawner.
    GatherableSpawnRuntime(const aoc::world::GatheringCatalog& gathering_catalog,
                           const aoc::world::GatherableActorPidCatalog& pid_catalog,
                           const aoc::world::GatheringTuning& tuning, std::optional<double> respawn_override_seconds,
                           uint32_t rng_seed, IGatherableSpawnApplierSink& sink, double visibility_radius_cm,
                           std::optional<std::string> database_url = std::nullopt,
                           std::function<std::optional<int>(uint64_t)> certification_tier = {});

    /// Starts the worker thread -- see GatherableSpawnService::start.
    void start(std::filesystem::path design_directory, const aoc::world::GatheringCatalog& gathering_catalog,
               const aoc::world::FoliageCellCatalog& foliage_cells,
               const aoc::world::FoliageInstancePositionCatalog& foliage_instances, std::function<double()> clock);
    /// Stops the worker thread; safe to call even if start() never was.
    void stop();
    /// The combat tick's own call: applies what the worker decided and
    /// materialises/dematerialises by player range -- see
    /// GatherableSpawnApplier::tick for `population_tick_ms`.
    void tick(::ClientTable& clients, double now_seconds, int population_tick_ms);

    GatherableSpawnApplier& applier() { return applier_; }
    GatherableSpawnService& service() { return *service_; }

private:
    std::unique_ptr<GatherableSpawnService> service_;
    GatherableSpawnApplier applier_;
};

}  // namespace aoc::net
