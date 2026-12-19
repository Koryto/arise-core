    // ---- The navmesh (world/nav_mesh.h, world/nav_course.h; docs/navmesh.md) ----
    //
    // Where it covers both ends, a creature's chase, its leash walk and its
    // walk home go round what stands in the way along the navmesh's corners,
    // which become the walk's goal and the rest of its `NpcWalker::path`
    // (`step_walk_path`). Where it has no way to the target -- a roof, a
    // rock, behind a closed wall -- the chase goes as near as it can and says
    // it is unreachable, so the evade clock and the leash's NavAbuse trigger
    // give it up (`evade.unreachable_seconds`): no second clock. Where it
    // covers neither end, or with no navmesh at all, or `navmesh.enabled`
    // off, every walk is the one it had before (`grounded_chase`'s own plan,
    // the footsteps back).
    //
    // Points handed to the navmesh are feet: a creature's z less its
    // standing height, and the route's corners get it back.

    /// The set `terrain/verra-nav/` beside the runtime (one file per region,
    /// streamed in small tile chunks), else the single file
    /// `terrain/verra-nav.bin`; both are what `aoc_navbuild` writes. Opened
    /// once, at start (`GameServer::start`). Without either, or with
    /// `navmesh.enabled` off, it is empty and every walk goes the way it
    /// went before (`NavWay::Off`).
    const aoc::world::NavMesh& nav_mesh();
    aoc::world::NavMesh nav_mesh_;
    aoc::net::TownNavmesh town_navmesh_;
    bool nav_mesh_loaded_ = false;
    void apply_town_navmesh(int64_t node_guid, const std::string& node_name, uint8_t level,
                            const std::vector<aoc::protocol::emit::NodeLayoutItem>& items);
    std::optional<double> nav_floor_under(double x, double y, double z, double standing_cm,
                                          aoc::world::NavMesh::Agent agent = aoc::world::NavMesh::Agent::Default);

    /// Retail's two agents (world/nav_build.h `retail_nav_agents`: radius 35
    /// and 200 cm): a creature wider than this walks the large one's mesh.
    /// Chosen: how retail's server picks an agent for a body between the two
    /// is in none of the evidence sources.
    static constexpr double kNavLargeBodyCm = 120.0;
    static aoc::world::NavMesh::Agent nav_agent_of(const aoc::world::NpcCombatant& npc);
    /// A step a chase may cover between two plans, for passing a corner: a
    /// tick held up by a tenth of a second (chosen; the combat tick is 16 ms).
    static constexpr double kNavStepSeconds = 0.1;
    static double nav_now_s();

    // Each creature's course along the navmesh while it chases, planned
    // again as its target moves (`NavCourse`); keyed by actor, under
    // `client_mu_`, forgotten with the rest of its AI (`forget_creature_ai`).
    std::map<uint64_t, aoc::world::NavCourse> npc_nav_courses_;
    void forget_creature_nav(uint64_t actor);
    double nav_goal_z(const aoc::world::NavMesh& nav, const aoc::world::NpcCombatant& npc,
                      const aoc::world::Contender& who, double standing);
    std::optional<aoc::world::ChasePlan> nav_chase_plan(const aoc::world::NpcCombatant& npc,
                                                        const aoc::world::Contender& who, const ChaseStop& stop);
    std::optional<bool> nav_way_to(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who);
    std::optional<bool> nav_goal_off_mesh(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who);
    bool tank_wall_standing() const;
    void detour_walk_around_walls(const aoc::world::NpcCombatant& npc, std::vector<aoc::world::WalkPoint>& route);

    /// The way back to a place and where it ends: `end` is the place, or the
    /// edge of a standing Tank Wall's footprint when the place lies inside
    /// it (`route_around_tank_wall` replaced it), so the walk stops outside
    /// the Cube. The walk ends there like any other (its time runs out or
    /// it arrives): `arrive_home` / `arrive_at_leash_point` run on its stop.
    struct WayBack {
        std::vector<aoc::world::WalkPoint> via;
        aoc::world::WalkPoint end;
    };
    WayBack way_back(const aoc::world::NpcCombatant& npc, double x_cm, double y_cm, double z_cm);
    aoc::world::NavPlan ambient_nav_leg(const aoc::world::NpcCombatant& npc, const aoc::world::AmbientPoint& target);

    // Tile chunks read on their own thread (world/nav_read_ahead.h). Whole
    // regions were 100-150 MB; their first reads used to stop every player.
    aoc::world::NavReadAhead nav_ahead_;
    uint64_t nav_ahead_ticks_ = 0;
    // Chosen, not read: the optional margin looks this far round each player,
    // beyond the protected actor close band. Read-ahead tiles go in this many a tick
    // (~1-2 ms of Detour's addTile at ~10-17 us a tile, measured: 11,552
    // tiles in 89-200 ms).
    static constexpr double kNavAheadCm = 50000.0;
    // NavMesh's nearest-polygon search extends 3 m in x/y (world/nav_mesh.cpp kExtents).
    static constexpr double kNavQueryCm = 300.0;
    static constexpr size_t kNavAheadTilesPerTick = 128;
    // Combat ticks a second: kCombatTick (game_server.h) changing moves this with it, rather than
    // silently falling out of step with "once a second" below.
    static constexpr uint64_t kNavAheadEveryTicks = 1000 / kCombatTick.count();
    // Chosen: a region no player came within `ahead` of for this many once-a-second batches goes even while the
    // byte budget (6 GB live) has room: until it is full nothing is let go, and on 2026-11-02 the host had swapped
    // out 4 GB of the server's 8. Half an hour keeps an area a group comes back to; a region asked for again is
    // read ahead off the combat thread like any other.
    static constexpr uint64_t kNavIdleBatches = 30 * 60;
    void tick_nav_read_ahead();
