// Out-of-line GameServer members split from npc_navmesh.inl (#35 phase B).
#include "net/game_server/game_server.h"   // first: winsock order on Windows
#include "features/combat/data/tank_wall_interception.h"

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
const aoc::world::NavMesh& GameServer::nav_mesh() {
    if (nav_mesh_loaded_) return nav_mesh_;
    nav_mesh_loaded_ = true;
    spdlog::info("[Movement] Navmesh: {}", creature_ai().describe_navmesh());
    if (!creature_ai().navmesh.enabled) return nav_mesh_;
    const auto terrain = aoc::util::resolve_runtime_directory("terrain");
    if (std::error_code error; std::filesystem::is_regular_file(terrain / "verra-nav" / "index.json", error)) {
        nav_mesh_ = aoc::world::NavMesh::load(terrain / "verra-nav", aoc::world::NavMesh::kStreamTilesPerSide);
        if (!nav_mesh_.empty()) {
            nav_mesh_.set_region_byte_budget(creature_ai().navmesh.region_byte_budget_mb * 1024ull * 1024ull);
            spdlog::info("[Movement] Navmesh pack: {} (client {}), {} tile chunks in {}, streamed ahead of "
                         "players, held to {} MB",
                         nav_mesh_.pack_name().empty() ? "unstamped" : nav_mesh_.pack_name(),
                         nav_mesh_.pack_client_version().empty() ? "unknown" : nav_mesh_.pack_client_version(),
                         nav_mesh_.regions(), (terrain / "verra-nav").string(),
                         creature_ai().navmesh.region_byte_budget_mb);
            town_navmesh_.load(terrain / "verra-nav");
            return nav_mesh_;
        }
        spdlog::warn("[Movement] {} was not read: {}", (terrain / "verra-nav").string(), nav_mesh_.problem());
    }
    const auto path = terrain / "verra-nav.bin";
    nav_mesh_ = aoc::world::NavMesh::load(path);
    if (!nav_mesh_.empty())
        spdlog::info("[Movement] Navmesh: {} tiles from {}", nav_mesh_.tiles(), path.string());
    else if (!nav_mesh_.problem().empty())
        spdlog::warn("[Movement] {} was not read: {}", path.string(), nav_mesh_.problem());
    else
        spdlog::info("[Movement] No navmesh at {}: creatures walk as before", path.string());
    return nav_mesh_;
}


void GameServer::apply_town_navmesh(int64_t node_guid, const std::string& node_name, uint8_t level,
                            const std::vector<aoc::protocol::emit::NodeLayoutItem>& items) {
    (void)nav_mesh();
    if (town_navmesh_.empty() || nav_mesh_.empty()) return;
    town_navmesh_.apply(nav_mesh_, node_guid, node_name, level, items);
}


/// The navmesh floor under a body standing `standing_cm` tall at (x, y, z),
/// near its feet; nothing off the navmesh. What puts a pet or a creature
/// on a town's floor rather than half under it.
std::optional<double> GameServer::nav_floor_under(double x, double y, double z, double standing_cm,
                                          aoc::world::NavMesh::Agent agent) {
    return nav_mesh().floor(x, y, z - standing_cm, agent);
}

aoc::world::NavMesh::Agent GameServer::nav_agent_of(const aoc::world::NpcCombatant& npc) {
    return npc.body_radius_cm > kNavLargeBodyCm ? aoc::world::NavMesh::Agent::Large
                                                : aoc::world::NavMesh::Agent::Default;
}

/// The clock a `NavCourse` plans by.
double GameServer::nav_now_s() { return steady_seconds(std::chrono::steady_clock::now()); }

void GameServer::forget_creature_nav(uint64_t actor) { npc_nav_courses_.erase(actor); }


namespace {
/// How near their floor a chase's goal at `who` snaps (world/nav_chase.h `nav_goal_feet`): retail's climb height at a
/// grounded floor they are known to stand on -- a perch with no navmesh on top stays a perch (#1704) -- and any floor
/// under a guess (their z less a player's standing height, in the air).
double chase_snap_cm(const aoc::world::Contender& who) {
    return who.floor_cm && who.floor_grounded ? aoc::world::kNavRiseCm : aoc::world::kNavSnapAnyCm;
}
}  // namespace

/// Where a chase on the navmesh aims at `who`, a walker's height: the floor nearest their feet (`who.floor_cm`, a
/// jump keeping its takeoff floor; world/nav_chase.h `nav_goal_feet`), else the chase's own (`chase_goal_z_cm`).
double GameServer::nav_goal_z(const aoc::world::NavMesh& nav, const aoc::world::NpcCombatant& npc,
                      const aoc::world::Contender& who, double standing) {
    const double feet = who.floor_cm.value_or(who.z_cm - aoc::world::kPlayerStandingHeightCm);
    const double fallback =
        who.floor_cm.value_or(aoc::world::chase_goal_z_cm(who.z_cm, visible_landscape(who.x_cm, who.y_cm), standing) -
                              standing);
    return aoc::world::nav_goal_feet(nav, who.x_cm, who.y_cm, feet, fallback, nav_agent_of(npc), chase_snap_cm(who)) +
           standing;
}


/// Whether where `who` stands is off the navmesh for `npc`'s chase (world/nav_chase.h `nav_goal_off_mesh`): retail's
/// `bUseFallbackLocation`, the path flag of a creature already at its goal (protocol notes section 1).
/// One floor query, no path. Nothing where the navmesh has nothing to say (no mesh, a region not held yet, outside
/// the area it was built for).
std::optional<bool> GameServer::nav_goal_off_mesh(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who) {
    const auto& nav = nav_mesh();
    if (nav.empty()) return std::nullopt;
    const auto agent = nav_agent_of(npc);
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    const aoc::world::NavMesh::Point from{npc.x, npc.y, npc.z - standing};
    const aoc::world::NavMesh::Point feet{who.x_cm, who.y_cm,
                                          who.floor_cm.value_or(who.z_cm - aoc::world::kPlayerStandingHeightCm)};
    if (!nav.path_ready(from, feet) || !nav.covers(feet.x, feet.y, agent)) return std::nullopt;
    return aoc::world::nav_goal_off_mesh(nav, feet, agent, chase_snap_cm(who));
}


/// The chase's way by the navmesh (`chase`, npc_movement.inl), as a plan
/// `grounded_chase` walks like its own (world/nav_chase.h): the corners
/// to the target, stopping at the chase's own stop (`chase_stop_cm`), or
/// as near as it gets and unreachable. Nothing where the navmesh has
/// nothing to say: the chase it had.
std::optional<aoc::world::ChasePlan> GameServer::nav_chase_plan(const aoc::world::NpcCombatant& npc,
                                                        const aoc::world::Contender& who, const ChaseStop& stop) {
    const auto& nav = nav_mesh();
    if (nav.empty()) return std::nullopt;
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    const double goal_z = nav_goal_z(nav, npc, who, standing);
    const auto plan_from = [&](const aoc::world::NavMesh::Point& from) {
        auto plan = aoc::world::nav_chase_plan(npc_nav_courses_[npc.actor_guid], nav, from,
                                               {who.x_cm, who.y_cm, goal_z - standing}, {who.x_cm, who.y_cm, goal_z},
                                               standing, chase_stop_cm(stop), nav_now_s(),
                                               run_speed(npc) * std::max(0.0, stop.speed_multiplier) * kNavStepSeconds,
                                               nav_agent_of(npc));
        if (!plan) npc_nav_courses_.erase(npc.actor_guid);
        return plan;
    };
    const aoc::world::NavMesh::Point feet{npc.x, npc.y, npc.z - standing};
    auto plan = plan_from(feet);
    // In water deeper than a wade the navmesh has no way from its feet: from the bank it wades out to (#1828).
    if (!plan) {
        const auto bank = aoc::world::nav_wade_out(nav, feet, creature_ai().navmesh.wade_out_cm, nav_agent_of(npc));
        if (bank.x != feet.x || bank.y != feet.y) plan = plan_from(bank);
    }
    if (plan) detour_walk_around_walls(npc, plan->route);
    return plan;
}


/// Whether the navmesh walks all the way from `npc` to where `who` stands now, for the path flag of a fight tick that
/// asks no chase (`fight_with_plan`, step 4): nothing moves, no course is kept. Nothing where the navmesh has nothing
/// to say (no mesh, or neither end on it).
std::optional<bool> GameServer::nav_way_to(const aoc::world::NpcCombatant& npc, const aoc::world::Contender& who) {
    const auto& nav = nav_mesh();
    if (nav.empty()) return std::nullopt;
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    const double goal_z = nav_goal_z(nav, npc, who, standing);
    const aoc::world::NavMesh::Point goal{who.x_cm, who.y_cm, goal_z - standing};
    const aoc::world::NavMesh::Point feet{npc.x, npc.y, npc.z - standing};
    auto plan = aoc::world::plan_nav_way(nav, feet, goal, nav_agent_of(npc), aoc::world::kNavRiseCm);
    if (plan.way == aoc::world::NavWay::Off) {   // from the bank it wades out to, as its chase does (#1828)
        const auto bank = aoc::world::nav_wade_out(nav, feet, creature_ai().navmesh.wade_out_cm, nav_agent_of(npc));
        if (bank.x != feet.x || bank.y != feet.y)
            plan = aoc::world::plan_nav_way(nav, bank, goal, nav_agent_of(npc), aoc::world::kNavRiseCm);
    }
    if (plan.way == aoc::world::NavWay::Off) return std::nullopt;
    return plan.way == aoc::world::NavWay::Walk;
}


/// Whether any Tank Wall zone is placed (expired or not: the detour judges
/// that). The per-step detour asks first, so a walk with no wall in the
/// world builds no route.
bool GameServer::tank_wall_standing() const {
    const auto& zones = lingering_zones_.all();
    return std::any_of(zones.begin(), zones.end(),
                       [](const auto& zone) { return zone.record().id == aoc::combat::kTankWallRecord; });
}


/// A standing Tank Wall is an obstacle for the walk's lifetime. The
/// navmesh is static, so the detour is applied to the route after it is
/// planned and disappears when the wall expires.
void GameServer::detour_walk_around_walls(const aoc::world::NpcCombatant& npc, std::vector<aoc::world::WalkPoint>& route) {
    if (route.empty()) return;
    if (!tank_wall_standing()) return;   // nearly every walk: nothing is built for it
    const auto now = std::chrono::steady_clock::now();
    std::vector<std::array<double, 3>> path;
    path.reserve(route.size() + 1);
    path.push_back({npc.x, npc.y, npc.z});
    for (const auto& point : route) path.push_back({point.x, point.y, point.z});
    for (const auto& zone : lingering_zones_.all())
        path = aoc::combat::route_around_tank_wall(zone, path, npc.body_radius_cm, now);
    route.clear();
    route.reserve(path.size() - 1);
    for (size_t i = 1; i < path.size(); ++i) route.push_back({path[i][0], path[i][1], path[i][2]});
}


/// The way back to a place (`walk_home`, `walk_to_leash_point`): the
/// navmesh's corners where it walks all of it (world/nav_chase.h
/// `nav_way_back`), else the creature's own footsteps (`footsteps_back`).
/// Either way the footsteps are spent.
GameServer::WayBack GameServer::way_back(const aoc::world::NpcCombatant& npc, double x_cm, double y_cm, double z_cm) {
    auto footsteps = footsteps_back(npc);
    npc_nav_courses_.erase(npc.actor_guid);
    const auto& nav = nav_mesh();
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    // Corners (or, with no mesh, footsteps) then the place, each
    // detoured round a standing wall; the last point is where it ends.
    const auto finish = [&](std::vector<aoc::world::WalkPoint> with_end) {
        with_end.push_back({x_cm, y_cm, z_cm});
        detour_walk_around_walls(npc, with_end);
        WayBack out;
        out.end = {x_cm, y_cm, z_cm};
        const auto last = with_end.back();   // home, or the edge point that replaced it
        if (last.x != x_cm || last.y != y_cm || last.z != z_cm) out.end = last;
        with_end.pop_back();
        out.via = std::move(with_end);
        return out;
    };
    if (nav.empty()) return finish(std::move(footsteps));   // the footsteps still go round a wall put on them
    auto way = aoc::world::nav_way_back(nav, {npc.x, npc.y, npc.z - standing}, {x_cm, y_cm, z_cm - standing},
                                        standing, nav_agent_of(npc));
    if (!way) return finish(std::move(footsteps));
    auto out = finish(std::move(*way));
    spdlog::info("[Movement] {} goes back by the navmesh: {} corners", npc.id, out.via.size());
    return out;
}


/// The navmesh's way for an out-of-combat leg from where the creature stands to `target` (`ambient_start_leg`): one Detour
/// search, planned only when the ray between the two is blocked (`ambient_leg_walk`). Off with no navmesh or where it has
/// nothing to say, and where the ray is clear: the straight leg. The point's own z picks the floor when it has one.
aoc::world::NavPlan GameServer::ambient_nav_leg(const aoc::world::NpcCombatant& npc, const aoc::world::AmbientPoint& target) {
    const auto& nav = nav_mesh();
    if (nav.empty()) return {};
    // No ground dry run (the `false`): the navmesh alone answers, and `walk()` reads no pace -- this one is a walker that cannot move.
    const aoc::world::AmbientGroundCheck::Pace unread{};
    if (ambient_leg_walk(npc, {npc.x, npc.y}, target, unread, false)) return {};
    const double standing = aoc::world::standing_height_of(npc.monster_definition);
    const double feet = npc.z - standing;
    return aoc::world::nav_leg_way(nav, {npc.x, npc.y, feet}, {target.x, target.y, target.z_cm.value_or(feet)},
                                   nav_agent_of(npc));
}


/// What the reader has read goes to the navmesh, whose next region read
/// ahead takes a slice of its tiles; and once a second the regions round
/// each player not held yet are asked for. Under `client_mu_`, from the
/// combat tick.
void GameServer::tick_nav_read_ahead() {
    if (!nav_mesh_loaded_ || !nav_mesh_.regions() || !config_.native_mode || is_relay_mode()) return;
    if (++nav_ahead_ticks_ % kNavAheadEveryTicks == 0) {
        const double required = std::max(population_radius_cm_, world_object_radius_cm_) *
                                    aoc::world::MonsterPopulation::kCloseRadiusScale + kNavQueryCm;
        const double ahead = std::max(kNavAheadCm, required * aoc::world::MonsterPopulation::kCloseRadiusScale);
        // Protect the entire player pass before any admission. A previously prefetched margin must yield
        // to somebody's actual position, including a player reached later in this loop.
        nav_mesh_.begin_touch_batch();
        for (const auto& [client_key, cs] : clients_) {
            if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;
            const double x = (*cs.position_current)[0], y = (*cs.position_current)[1];
            if (creature_ai().navmesh.read_ahead)
                nav_mesh_.touch_held(x - ahead, y - ahead, x + ahead, y + ahead, false);
            // The full actor close band stays resident, including the query's 3 m search extent. Chunk
            // boundaries must not change nearby navigation while players can still see/interact with it.
            nav_mesh_.touch_held(x - required, y - required, x + required, y + required);
        }
        nav_mesh_.end_touch_batch();
        nav_mesh_.let_go_idle(kNavIdleBatches);
        std::vector<aoc::world::NavMesh::RegionFile> wanted;
        for (const auto& [client_key, cs] : clients_) {
            if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;
            const double x = (*cs.position_current)[0], y = (*cs.position_current)[1];
            auto files = nav_mesh_.unread(x - kNavQueryCm, y - kNavQueryCm, x + kNavQueryCm, y + kNavQueryCm);
            for (auto& file : files) wanted.push_back(std::move(file));
        }
        for (auto& file : nav_mesh_.unread_queries()) wanted.push_back(std::move(file));
        for (const auto& [client_key, cs] : clients_) {
            if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;
            const double x = (*cs.position_current)[0], y = (*cs.position_current)[1];
            auto files = nav_mesh_.unread(x - required, y - required, x + required, y + required);
            for (auto& file : files) wanted.push_back(std::move(file));
        }
        if (creature_ai().navmesh.read_ahead) for (const auto& [client_key, cs] : clients_) {
            if (cs.phase < ClientState::CONNECTED || !cs.position_current) continue;
            const double x = (*cs.position_current)[0], y = (*cs.position_current)[1];
            auto files = nav_mesh_.unread(x - ahead, y - ahead, x + ahead, y + ahead);
            for (auto& file : files) wanted.push_back(std::move(file));
        }
        nav_ahead_.replace_wanted(wanted);
    }
    for (auto& read : nav_ahead_.take()) nav_mesh_.hand_in(std::move(read));
    nav_mesh_.hold_ahead(kNavAheadTilesPerTick);
}
