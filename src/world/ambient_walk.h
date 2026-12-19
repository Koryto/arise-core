#pragma once
// What a creature does out of combat, and the rule that walks it
// (docs/creature-ambient-walk.md; stage B of feature/npc-patrol-routes).
//
//   AmbientCatalog   design/population-ambient.json (design generator): one placement, by its
//                    population_guid and class path, resolves to an AmbientPlan -- stand, wander with the
//                    class's values and the row's own on top, or patrol a route.
//   AmbientRule      the pure rule of one creature, seeded per instance: the waypoints built up front (retail's Sequence
//                    or Random generation), the traversal (OutAndBack, Loop or Random), a delay +- deviation between
//                    legs; or, for a patrol, the route's chain of points. No global state.
//   AmbientWalkService  the per-creature state machine waiting -> walking -> waiting, driven by the time it is
//                    handed; what it asks of the world goes through IAmbientWalkSink.
//
// Nothing here moves a creature: the sink starts a leg and reports it ended. A Patrol row with a route walks it as a chain of
// points (stage D, docs/creature-ambient-walk.md "Patrol"); the same `ambient` walker carries it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "world/patrol_route.h"

namespace aoc::world {

struct AmbientPoint {
    double x = 0;
    double y = 0;
    /// A patrol point's feet z (PatrolWaypoint::z_cm: checked at one point, INFERRED beyond it), only for picking a nav floor,
    /// never to place a body. A wander's points carry the feet z their path check answered when generated, so the next check
    /// starts on that floor; none where the sink does not know the ground.
    std::optional<double> z_cm;
};

/// What one placement does out of combat.
/// ENpcAIWanderStrategy (client type layout): Random, Loop, OutAndBack. It picks both how the waypoints are
/// generated (Random: a point in the square; the others: Sequence, protocol-ref reading byte +0x5dc) and the order they are
/// walked in (protocol-ref).
enum class AmbientStrategy { OutAndBack, Loop, Random };

struct AmbientPlan {
    bool walks = false;              // false: it stands; otherwise it wanders, or patrols when `route` is set
    // The defaults are also the bag for a class with no value of its own: the most common values over the world's classes,
    // INFERRED (docs/creature-ambient-walk.md "Class values": RadiusMax 600 in 615 classes, Delay 8 in 462, Deviation 2 in
    // 685; the minimum 300 is Skeleton's, Wolf's and Goblin's).
    double radius_min_cm = 300;      // Wander_RadiusMin
    double radius_max_cm = 600;      // Wander_RadiusMax
    double delay_s = 8;              // Wander_Delay
    double deviation_s = 2;          // Wander_DelayDeviation
    // A missing Wander multiplier: GUESS (docs/creature-ambient-walk.md "Values for the first stage": 0.3, not 1.0, until
    // the 274 classes with None are resolved; Scorpion_Small_Sandy was seen at 140, not full speed). The multiplier of the
    // creature's own MaxRunSpeed (the caller multiplies: it knows the definition); MoveSpeedMult (1.05 + 0.1 x rank,
    // design/stat-initializers.json:3536-3537) is applied per creature by the walker tick (`fight_walk_scale`), not here.
    double speed_multiplier = 0.3;
    double arrival_cm = 10;          // ST_Skeleton's Wander ArrivalDistance, docs/creature-ambient-walk.md "Wander"
    int waypoints = 6;               // ctor default, protocol-ref, docs/creature-ambient-walk.md "Wander"
    AmbientStrategy strategy = AmbientStrategy::OutAndBack;   // ctor default, same
    double angle_deg = 45;           // MaxAngle, ctor default, same
    // A Patrol row's route; null for a wander. `arrival_cm` and `speed_multiplier` above are then the patrol's own. The
    // strategy and start point are the row's or the task constructor's (protocol-ref: Reverse, Closest).
    std::shared_ptr<const PatrolRoute> route;
    PatrolStrategy route_strategy = PatrolStrategy::kReverse;
    PatrolStartPoint route_start = PatrolStartPoint::kClosest;
};

/// design/population-ambient.json. `load` never throws: a missing or malformed file is an empty catalog and a
/// `problem()`, and every placement then stands.
class AmbientCatalog {
public:
    /// The record's name in the server's design directory (AOC_DESIGN_RECORDS, src/main.cpp).
    static constexpr const char* kFile = "population-ambient.json";
    static AmbientCatalog load(const std::filesystem::path& file);
    static AmbientCatalog load_from_design(const std::filesystem::path& design_dir) { return load(design_dir / kFile); }

    const std::string& problem() const { return problem_; }
    bool empty() const { return rows_.empty() && classes_.empty(); }
    std::size_t rows() const { return rows_.size(); }
    std::size_t classes() const { return classes_.size(); }
    /// The routes a creature can walk: a route of the world (not an encounter's) with two points or more.
    std::size_t routes() const { return routes_.size(); }

    /// The plan of one placement. Radii come from, in this order: the row's own wander settings (EnterState protocol-ref
    /// copies them), the row's tree parameter overrides (`parms`, Wander_* keys), the class's bag, the fallback bag.
    /// Delay, deviation and speed are the tree's: the row's own `delay`, `deviation` and `wander_speed` are not read
    /// (EnterState does not copy +0x5cc/+0x5d0/+0x5d4), only `parms`, the class and the fallback apply. A row whose
    /// `parms` set Ambush or Dormant true stands. A row not in the file stands (spawn_record 0 included); a class not in the file
    /// stands on a Default row and walks the fallback bag on a Wander row.
    /// A Patrol row walks its route (docs/creature-ambient-walk.md, "What the server does with a Patrol row"): the strategy,
    /// start point, arrival and speed are the row's when it overrides the task (an absent key is the task constructor's
    /// value), else the class's tree's and the constructor's (the speed takes the row's tree parameter first). It stands without a usable route, in a patrol group (GroupID != 0, stage F), with a class whose
    /// tree answers it with anything but patrol (wander: the wander plan) and on a strategy of Stop.
    AmbientPlan resolve(uint64_t population_guid, const std::string& class_path) const;

private:
    enum class Behaviour { Default, Patrol, Stationary, Wander };
    struct Override {
        std::optional<double> radius_min, radius_max, delay, deviation, speed;
    };
    struct RowWander {
        std::optional<double> radius_min, radius_max, angle;
        std::optional<int> waypoints;
        std::optional<AmbientStrategy> strategy;
    };
    /// The row's bOverridePatrolTaskSettings values (design generator "patrol"). An absent key is the task
    /// constructor's value (protocol-ref), not the class's.
    struct RowPatrol {
        std::optional<PatrolStartPoint> start;
        std::optional<PatrolStrategy> strategy;
        std::optional<double> arrival;
        std::optional<double> speed;   // the row's SpeedMultiplierExpression as a number; empty: 1.0
    };
    struct Row {
        Behaviour behaviour = Behaviour::Default;
        RowWander wander;  // the row's bOverrideWanderTaskSettings values
        Override parms;    // the row's Wander_* tree parameter overrides
        std::optional<double> patrol_speed_parm;   // the row's Patrol_PathingSpeedMultiplier tree parameter
        bool ambush = false;   // parms Ambush or Dormant is true: the tree's first Idle state stands
        std::optional<uint64_t> route;   // PatrolRouteId
        int group = 0;                   // GroupID; 0: none
        std::optional<RowPatrol> patrol; // present only when the row overrides the patrol task
    };
    struct ClassValues {
        bool wanders = false;                 // "default" is "wander"; "stands" and "no tree" stand
        Override bag;                         // the class's own values; absent keys take the fallback bag
        std::string patrol_answer;            // the tree's answer to a Patrol row: patrol, wander, stands, conditional, or ""
        std::optional<double> patrol_arrival, patrol_speed;   // the class's Patrol task, resolved by the generator
        std::optional<PatrolStrategy> patrol_strategy;
    };
    /// The plan of a Patrol row that walks its route; nothing where it stands.
    std::optional<AmbientPlan> patrol_plan(const Row& row, const ClassValues* cls) const;
    std::unordered_map<uint64_t, Row> rows_;
    std::map<std::string, ClassValues> classes_;
    std::unordered_map<uint64_t, std::shared_ptr<const PatrolRoute>> routes_;
    std::string problem_;
};

/// The caller's path check for one leg between two points: the spot the leg ends on when it can be walked (x, y and the feet z
/// in `z_cm`; within the plan's arrival of `to`), nullopt when it cannot (a wall, a ledge, a face too steep). The generator
/// keeps that z on the accepted point (the point itself stays the one drawn) and starts the next check at the end spot.
using AmbientPathCheck = std::function<std::optional<AmbientPoint>(const AmbientPoint& from, const AmbientPoint& to)>;

/// The pure rule of one creature.
class AmbientRule {
public:
    AmbientRule(const AmbientPlan& plan, uint64_t seed);

    /// How far `continue_generation` got.
    enum class Generated {
        Done,     // the route is complete
        Failed,   // a waypoint found no point in its 20 tries (or a Loop's closing leg was refused): no route, the next start begins over
        Paused    // `may_try` said no: the generation waits where it is
    };
    /// Starts building the waypoints around `pivot`, 20 tries each (docs/creature-ambient-walk.md "Generation"), with a clear path
    /// from where the walk to the point before ended (`standing` for the first, the pivot where it is not given): the points
    /// are drawn from the points before and from the pivot (GenWaypoints.c:88-89), so a leg is as long as retail's, and only
    /// the check starts at the end spot, or where the creature stands. OutAndBack accepts a point only when the leg back to the
    /// point before it passes too, from the spot the walk to this one ends on (ours: the route is walked both ways; the walker
    /// starts that leg back from the spot the walk to the point after it ended, so the check is exact at the turn only, "Which
    /// points are valid" in the doc).
    /// Random: a point in the square +-Max with Min < d < Max from the pivot (protocol-ref).
    /// Sequence (Loop and OutAndBack, protocol-ref): from a random heading, a step of 0.3-0.6 x Max from the previous
    /// point, the heading rotated by +-MaxAngle (uniform: INFERRED), the point within Max of the pivot; out of range, the
    /// heading turns 180 degrees once, when the previous point is past 0.8 x Max or after 15 tries. A Loop's closing leg (from
    /// where the walk to the last point ended to the first point) is checked too (ours, INFERRED: retail checks the agent to
    /// each point only). A point that finds none in its tries gives the route up (`Generated::Failed`): no route, and the next
    /// start begins over.
    /// A generation in pieces (stage E4: the service spends a few tries a pass, not a whole route): it pauses only between two
    /// tries -- never inside one, and a check is never cut: the forward check and the leg back of a try go together -- so it
    /// draws the same numbers in the same order whatever the pauses. The waypoints stay unseen (`complete` false) until the
    /// last is found. This drops any route and any generation under way and draws the Sequence's first heading.
    void start_generation(const AmbientPoint& pivot, const std::optional<AmbientPoint>& standing = std::nullopt);
    /// Goes on with the generation `start_generation` began, asking `may_try` before every try (an empty one: always). False pauses it.
    Generated continue_generation(const AmbientPathCheck& path_clear, const std::function<bool()>& may_try);
    /// A generation has started and is neither done nor failed.
    bool generating() const { return gen_.active; }
    bool complete() const { return !route_.empty(); }
    /// The route is given up: a wander's leg failed or was yielded, so the next generation builds it from where the creature
    /// stands (ours: retail keeps its route, no +0x5f5 reset in Wander_108/111/GenWaypoints). A generation under way is given
    /// up with it.
    void drop_route() {
        route_.clear();
        gen_ = Generation();
        index_ = 0;
        back_ = false;
    }
    const std::vector<AmbientPoint>& waypoints() const { return route_; }

    /// The traversal (protocol-ref): OutAndBack 0..n-1 and back to 0 without repeating an end (the ctor's default,
    /// protocol-ref), Loop 0..n-1 and round to 0, Random any index. `next_index` is the waypoint the next leg walks to.
    std::size_t next_index() const { return index_; }
    const AmbientPoint& next_target() const { return route_[index_]; }
    /// A reached leg is over: the next index (protocol-ref, docs/creature-ambient-walk.md "Wander"). A failed one (a wall, no
    /// way on) is not this: the service drops the route (`drop_route`) and builds it again.
    void leg_done();

    /// The wait between legs: delay +- deviation, uniform, never below 0.
    double next_delay_s();
    /// The wait after a failure (no route, a failed leg): the same, never below 8 s whatever the plan's delay.
    double next_retry_delay_s();

    const AmbientPlan& plan() const { return plan_; }

    // ---- Route mode (a plan with a `route`; stage D) ----
    // A patrol walks the route's waypoints in the traversal's order. Where a pause is 0 retail retargets the same tick
    // (Patrol_111.c:176-191), so the points up to the first paused one, or the traversal's end, are one *chain*, handed to the
    // sink as one walk. Each chain point remembers the cursor it was the target at, so a walk cut short resumes at that waypoint.
    struct Cursor {
        std::size_t index = 0;
        bool reversing = false;
        bool turned = false;   // a Loop that failed once: walked as a Reverse from then on (ours)
    };
    /// A route with no waypoint this near (cm) is not walked (docs/creature-ambient-walk.md, "What the server does with a Patrol row": 50 m; the server's bound, not retail's).
    static constexpr double kJoinWithinCm = 5000;
    /// The wait after a wander's failed leg, and the least a patrol chain that got nowhere waits: the wander's floor (INFERRED).
    static constexpr double kRetryFloorS = 8;
    /// The wait after a second failed chain with no waypoint reached between: INFERRED, ours. Retail's follow-up to a failed
    /// move is not protocol-analyzed (Patrol_111.c:154-156, :196).
    static constexpr double kRepeatFailWaitS = 60;
    /// A reached waypoint clears the failure count only when this many seconds (INFERRED, ours) have passed since the last
    /// failure: a creature blocked on a leg next to a point "reaches" it inside the arrival distance and would otherwise
    /// fail again at once, for ever, with no wait.
    static constexpr double kFailureClearS = 30;
    bool patrols() const { return plan_.route != nullptr; }
    /// Takes the route and picks the first waypoint: First is index 0, Closest the one nearest `at`, the creature's position
    /// when the task begins (Patrol_108.c:166-191). False when the route has fewer than two points.
    bool start(const AmbientPoint& at);
    /// The distance (cm) from `at` to the nearest waypoint; infinite without a route.
    double nearest_cm(const AmbientPoint& at) const;
    Cursor cursor() const { return {index_, back_, turned_}; }
    void set_cursor(const Cursor& c);
    /// WaypointPauseLengths[i], 0 past the list (Patrol_111.c:161-169).
    double pause_at(std::size_t index) const;
    /// The points from the cursor to the first paused one or the traversal's end, remembered as the open chain.
    std::vector<AmbientPoint> chain();
    /// The open chain was cut short with `left` of its points not reached (the one it was walking to included): the cursor
    /// goes back to that waypoint. 0 (nothing known) leaves the cursor at the chain's start.
    void chain_cancelled(std::size_t left);
    /// The open chain is over; returns the wait. `reached`: all of it was walked, the wait is its last point's pause and the
    /// cursor steps on from there; a reached chain lets the next failure clear the count (below). Not reached: it failed at the point `queued` places before
    /// the chain's end (the points behind it in the walker). The creature turns round (INFERRED, ours: retail keeps the index
    /// and its follow-up is not protocol-analyzed): the direction flips and the cursor goes to the waypoint behind the failed one
    /// (the failed one itself where there is none), so the next chain walks back; a Loop becomes a Reverse for good
    /// (`Cursor::turned`). The wait is 0, or `kRepeatFailWaitS` for a second failure with no waypoint reached between (a
    /// reached point, in this chain or an earlier one, clears the count only when `kFailureClearS` have passed since the last
    /// failure). `now_s`: the time the chain ended.
    /// `started_s`: when the chain was handed to the sink. A failure clears the count when a waypoint was reached
    /// since the last one and `kFailureClearS` have passed, or when the chain itself ran that long. A Loop's first failure at
    /// waypoint 0 takes the closing leg's way back (to the last point) only when the chain came from the last point.
    double end_chain(bool reached, std::size_t queued, double now_s, double started_s);

private:
    struct ChainPoint {
        AmbientPoint at;
        Cursor cursor;
    };
    double unit();                       // uniform in [0, 1)
    /// What a generation keeps between two tries. The points found so far are here, not in `route_`, until the last is found.
    struct Generation {
        bool active = false;
        AmbientPoint pivot;
        int wanted = 0;                   // the waypoint count, 2 at least
        int tries = 0;                    // spent on the waypoint being searched
        bool turned = false;              // Sequence: the heading turned round for this waypoint
        double heading = 0;               // Sequence: the last accepted heading
        AmbientPoint from;                // Sequence: the point before, the next one is drawn from it
        AmbientPoint at;                  // where the next check starts: where the creature stands, then where the walk to the last point ended
        std::vector<AmbientPoint> points;
    };
    /// One try at the waypoint being searched; true when its point was found and kept in `gen_`.
    bool try_random(const AmbientPathCheck& path_clear);
    bool try_sequence(const AmbientPathCheck& path_clear);
    Generated give_up_generation();
    void step_from(const Cursor& at);
    PatrolStrategy walk_strategy() const;   // the route's strategy, a turned Loop as Reverse
    AmbientPlan plan_;
    std::mt19937_64 rng_;
    std::vector<AmbientPoint> route_;
    Generation gen_;
    std::size_t index_ = 0;
    bool back_ = false;                  // OutAndBack and Reverse: on the way back
    bool turned_ = false;                // a Loop that turned round once
    bool lap_closed_ = false;            // the last reached chain ended at the last point: the next starts at 0 round the loop
    bool reached_since_fail_ = false;    // a chain was reached since the last failure
    int failures_ = 0;                   // failed chains since a waypoint was last reached (kFailureClearS after a failure)
    double last_fail_s_ = -std::numeric_limits<double>::infinity();   // when the last chain failed
    std::vector<ChainPoint> chain_;
};

/// The side of the service that faces the world, implemented by whoever owns the creatures.
class IAmbientWalkSink {
public:
    virtual ~IAmbientWalkSink() = default;
    /// Where the leg from `from` to `to` ends when the creature can walk it on its ground, nullopt when it cannot: the spot
    /// (x, y and the feet z in `z_cm`) it stands on once it has walked it as `plan` walks a leg (its speed, its arrival),
    /// which is where the next check starts.
    virtual std::optional<AmbientPoint> path_clear(uint64_t creature, const AmbientPoint& from, const AmbientPoint& to,
                                                   const AmbientPlan& plan) = 0;
    /// Where the creature stands now (x, y and the feet z in `z_cm`); nullopt where the sink does not know. Every route a wander
    /// builds -- the first, and the ones after a failed or yielded leg -- starts its first check here, not at the pivot (#46).
    virtual std::optional<AmbientPoint> standing(uint64_t) { return std::nullopt; }
    /// Walk through `points` in order (never empty) at `speed_multiplier` x the creature's own MaxRunSpeed, arriving within
    /// `arrival_cm` of the last, with no stop at the others. The sink answers with `AmbientWalkService::leg_ended`, passing the
    /// points still queued behind the one it ended on.
    /// `patrol`: the points are a Patrol route's chain. The navmesh's way round a wall is a patrol's rule only; a wander's leg
    /// stays the straight one inside its radius.
    virtual void start_leg(uint64_t creature, const std::vector<AmbientPoint>& points, double speed_multiplier,
                           double arrival_cm, bool patrol) = 0;
    /// The service abandons a leg it started (a fight took the creature, or nobody watches it any more). Returns the points it
    /// had not reached, the one it was walking to included; 0 where there was no leg.
    virtual std::size_t cancel_leg(uint64_t creature) = 0;
    /// The sweep's questions (`AmbientWalkService::sweep`). The creature exists and lives.
    virtual bool alive(uint64_t creature) = 0;
    /// Some connection has the creature open: a walk with no watcher is no walk.
    virtual bool watched(uint64_t creature) = 0;
    /// Something but its stroll has the creature: a fight on its map, or a walk of any other kind.
    virtual bool busy(uint64_t creature) = 0;
    /// The creature's stroll still has its walker (a teleport or a despawn may have taken it).
    virtual bool has_leg(uint64_t creature) = 0;
};

/// Monotonic seconds. The service reads it to stop building routes once a pass has spent its budget; it is handed in, so the
/// service reads no global clock and a test can make a check cost what it likes.
using AmbientClock = std::function<double()>;

class AmbientWalkService {
public:
    enum class State { Waiting, Walking, Yielded };

    /// What one pass (`tick`) may spend building wander routes, in seconds: 4 ms, a quarter of the 16 ms tick (ours, #46 stage
    /// E4). A check costs 15-220 us, an OutAndBack route 11 checks or more, and the worst pass asked 82 checks 1.83 times over
    /// (13-33 ms), so wanderers due together are spread over passes. The measurements: docs/creature-ambient-walk.md "When the
    /// route is built".
    static constexpr double kGenerationBudgetS = 0.004;

    /// `clock` and `generation_budget_s`: a pass stops starting tries once `clock` has moved `generation_budget_s` since the pass
    /// began (see `tick`). No clock: nothing is limited, and a pass builds every route it starts.
    AmbientWalkService(IAmbientWalkSink& sink, uint64_t seed, AmbientClock clock = nullptr,
                       double generation_budget_s = kGenerationBudgetS)
        : sink_(sink), seed_(seed), clock_(std::move(clock)), generation_budget_s_(generation_budget_s) {}

    /// Registers a creature. False, and nothing kept, for a plan that stands. A wander makes no check here: its waypoints are
    /// built by the `tick` that finds its first leg due (retail generates in its Tick, Wander_111.c:66-69), around `pivot` (its
    /// spawn), the first path check starting where the sink says the creature stands then (`IAmbientWalkSink::standing`; the
    /// pivot, where it does not know). Its first leg waits one delay so a crowd does not set off together (GUESS). A patrol's
    /// route starts from `at` (x and y: Closest measures from there; a wander does not read `at`), and its first leg is due at once; a
    /// route with no waypoint within `AmbientRule::kJoinWithinCm` of `at` stands -- unless the sweep parked the creature: it
    /// then keeps its waypoint and direction.
    bool begin(uint64_t creature, const AmbientPlan& plan, const AmbientPoint& pivot, const AmbientPoint& at, double now_s);
    /// A fight takes the creature: an open leg is cancelled. A patrol keeps its waypoint index; a wander's route is dropped
    /// (`AmbientRule::drop_route`), walking or waiting, a route half built with it, and built again from where the creature stands.
    void yield(uint64_t creature);
    /// The fight is over and the creature is home: it waits one delay, then walks on (INFERRED, re-entering Idle after a
    /// leash: docs/creature-ambient-walk.md): a patrol from its kept waypoint, due at once (INFERRED: the task re-enters and
    /// picks its kept waypoint, Patrol_108.c:164), a wander along the route it still has, or a new one.
    void resume(uint64_t creature, double now_s);
    /// Dead or despawned: the creature and its parked cursor go.
    void forget(uint64_t creature) {
        creatures_.erase(creature);
        parked_.erase(creature);
    }
    /// The sink's leg ended: `reached` is false for a failed point or path. A patrol turns round; a wander drops its route and
    /// builds it again, from where the creature stands, at the next leg due (after the retry wait). `queued` is the walker's
    /// points behind the one it ended on (0 for a wander).
    void leg_ended(uint64_t creature, bool reached, double now_s, std::size_t queued = 0);
    /// The creature's walker is gone without a word (a GM nudge, a teleport, a replacing walk): a patrol's chain counts as
    /// cancelled, not failed at its last point -- the cursor stays at the chain's start and the chain is due at once. A wander
    /// ends it as failed.
    void leg_lost(uint64_t creature, double now_s);
    /// Starts the legs that are due. A wander with no route builds it first, its first check starting where the sink says the
    /// creature stands; a route that cannot be built waits another delay and is built again. Building is budgeted (stage E4):
    /// once the clock has moved `generation_budget_s` since the pass began, no creature starts another try -- a try is never cut,
    /// so a pass overshoots by at most one try, a check or two -- and a creature half way keeps its generation for the next
    /// pass (it stays Waiting, due). The first try of a pass always runs, so every pass makes progress. The creatures are served
    /// in the order of their ids, except after a pass that ran out: the next one starts with the creature after the one that
    /// ran out of budget (with the creature itself when it was refused without a single try), so that one creature with a
    /// long generation takes no more than its turn and the others are not starved behind it.
    void tick(double now_s);
    /// Every registered creature, once per world tick, then `tick`. Forgotten when it is gone or dead; dropped when watched by
    /// nobody (a living one's leg is discarded first, and a patrol's waypoint and direction are parked for its next `begin`);
    /// yielded when something else has it; resumed when that is over; a leg lost to a teleport is ended as failed. None
    /// registered: nothing is asked.
    void sweep(double now_s);

    std::optional<State> state(uint64_t creature) const;
    std::optional<std::size_t> next_index(uint64_t creature) const;
    /// The registered creatures, for the world's sweep over them; empty (and free) when none is.
    std::vector<uint64_t> creatures() const;

private:
    struct Creature {
        Creature(const AmbientPlan& plan, uint64_t seed, const AmbientPoint& at) : rule(plan, seed), pivot(at) {}
        AmbientRule rule;
        AmbientPoint pivot;
        State state = State::Waiting;
        double due_s = 0;
        double started_s = 0;   // when the open chain was handed to the sink
    };
    /// What one `tick` has spent building routes.
    struct Pass {
        double started_s = 0;                 // the clock when the pass began
        int tries = 0;                        // started in this pass
        std::optional<uint64_t> next_first;   // where the next pass starts, set by the first creature that was paused
    };
    /// One creature's turn in a `tick`.
    void tick_creature(uint64_t creature, Creature& c, double now_s, Pass& pass);
    /// Whether the pass may start another try: always the first, then while the budget is not spent.
    bool may_try(Pass& pass);
    /// Nobody watches the creature: its leg goes with no word, a patrol's cursor is parked, the registration ends.
    void drop_unwatched(uint64_t creature);
    /// Goes on building a wander's route round its pivot, as far as the pass allows; a generation not under way starts, with the
    /// first path check at the sink's `standing` (the pivot where none is known).
    AmbientRule::Generated build_route(uint64_t creature, Creature& c, Pass& pass);
    IAmbientWalkSink& sink_;
    uint64_t seed_;
    AmbientClock clock_;
    double generation_budget_s_;
    uint64_t next_first_ = 0;   // the creature a pass starts with (the lowest id not before it): moves on after a pass that ran out
    std::map<uint64_t, Creature> creatures_;
    std::map<uint64_t, AmbientRule::Cursor> parked_;   // a patrol nobody watches: where it was, for its next `begin`
};

/// Spatial index over patrolling creatures' routes (not their spawns or live spots). Lets the server keep a patrol
/// ticking while any player is within relevancy reach of ANY segment of its route -- so a patrol whose spawn lies
/// outside the open radius still walks into a farm, and stepping past the close radius while it walks away cannot
/// park it permanently out of range. Pure; O(1) cell lookups per player.
class PatrolRouteIndex {
public:
    static constexpr double kCellCm = 25000.0;

    void add(uint64_t actor, const std::shared_ptr<const PatrolRoute>& route, bool loop);
    void remove(uint64_t actor);
    void clear() {
        entries_.clear();
        cells_.clear();
    }
    bool empty() const { return entries_.empty(); }
    std::size_t size() const { return entries_.size(); }

    /// Actors whose patrol polyline passes within `radius_cm` (2D) of at least one point in `players`.
    void near_players(const std::vector<std::array<double, 2>>& players, double radius_cm,
                      std::unordered_set<uint64_t>& out) const;

private:
    struct Entry {
        double min_x = 0, max_x = 0, min_y = 0, max_y = 0;
        std::shared_ptr<const PatrolRoute> route;
        bool loop = false;
        int64_t cx0 = 0, cx1 = 0, cy0 = 0, cy1 = 0;
    };
    static uint64_t cell_key(int64_t cx, int64_t cy) {
        return (static_cast<uint64_t>(cx) << 32) ^ (static_cast<uint64_t>(cy) & 0xffffffffULL);
    }
    static bool within_route(const Entry& e, double px, double py, double radius_cm);
    std::unordered_map<uint64_t, Entry> entries_;
    std::unordered_map<uint64_t, std::vector<uint64_t>> cells_;
};

}  // namespace aoc::world
