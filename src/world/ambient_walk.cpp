// See ambient_walk.h; docs/creature-ambient-walk.md says where each value comes from.
#include "world/ambient_walk.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <numbers>
#include <spdlog/spdlog.h>

#include "util/random_hex.h"
#include "world/patrol_route.h"

namespace aoc::world {
namespace {

using Json = nlohmann::json;

// Sequence generation (protocol-ref, docs/creature-ambient-walk.md "Generation"): a step is 0.3-0.6 x Max, and the heading
// turns round once when the last point is past 0.8 x Max or after 15 tries.
constexpr double kStepMin = 0.3;
constexpr double kStepMax = 0.6;
constexpr double kTurnRoundAt = 0.8;
constexpr int kTurnRoundAfterTries = 15;
// Tries per Random waypoint: protocol-ref, docs/creature-ambient-walk.md "Generation".
constexpr int kTriesPerWaypoint = 20;

std::optional<double> number(const Json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) return std::nullopt;
    const double value = it->get<double>();
    if (!std::isfinite(value) || value < 0) return std::nullopt;
    return value;
}

std::optional<AmbientStrategy> strategy_named(const Json& object) {
    const auto it = object.find("strategy");
    if (it == object.end() || !it->is_string()) return std::nullopt;
    const std::string name = it->get<std::string>();
    if (name == "OutAndBack") return AmbientStrategy::OutAndBack;
    if (name == "Loop") return AmbientStrategy::Loop;
    if (name == "Random") return AmbientStrategy::Random;
    return std::nullopt;   // a value no row holds
}

// A tree parameter override as the generator writes it (design generator "parms"): `FloatValue`, or an
// `ExpressionEval` whose text is a number.
std::optional<double> parm_number(const Json& parms, const char* name) {
    const auto it = parms.find(name);
    if (it == parms.end() || !it->is_object()) return std::nullopt;
    if (const auto f = number(*it, "FloatValue")) return f;
    const auto e = it->find("ExpressionEval");
    if (e == it->end() || !e->is_object()) return std::nullopt;
    const auto text = e->find("Expression");
    if (text == e->end() || !text->is_string()) return std::nullopt;
    const std::string s = text->get<std::string>();
    char* end = nullptr;
    const double value = std::strtod(s.c_str(), &end);
    if (s.empty() || end != s.c_str() + s.size() || !std::isfinite(value) || value < 0) return std::nullopt;
    return value;
}

// A tree parameter the generator wrote as `BoolValue`: true only when it is true.
bool parm_flag(const Json& parms, const char* name) {
    const auto it = parms.find(name);
    if (it == parms.end() || !it->is_object()) return false;
    const auto v = it->find("BoolValue");
    return v != it->end() && v->is_boolean() && v->get<bool>();
}

// The names design generator writes for ENpcAIPatrolRouteStrategy (Loop 1, Reverse 2, Stop 3,
// client type layout) and for the row's StartPoint.
std::optional<PatrolStrategy> patrol_strategy_named(const Json& object, const char* key) {
    const auto it = object.find(key);
    if (it == object.end() || !it->is_string()) return std::nullopt;
    const std::string name = it->get<std::string>();
    if (name == "Loop") return PatrolStrategy::kLoop;
    if (name == "Reverse") return PatrolStrategy::kReverse;
    if (name == "Stop") return PatrolStrategy::kStop;
    return std::nullopt;
}

std::optional<PatrolStartPoint> patrol_start_named(const Json& object) {
    const auto it = object.find("start");
    if (it == object.end() || !it->is_string()) return std::nullopt;
    const std::string name = it->get<std::string>();
    if (name == "First") return PatrolStartPoint::kFirst;
    if (name == "Closest") return PatrolStartPoint::kClosest;
    return std::nullopt;   // None: the constructor's
}

// A creature's seed from the service's and its id.
uint64_t mix(uint64_t x) { return util::splitmix64(x + 0x9e3779b97f4a7c15ull); }

}  // namespace

AmbientCatalog AmbientCatalog::load(const std::filesystem::path& file) {
    AmbientCatalog out;
    try {
        std::ifstream in(file);
        if (!in) {
            out.problem_ = "cannot open " + file.string();
            return out;
        }
        const Json root = Json::parse(in);
        if (const auto it = root.find("classes"); it != root.end() && it->is_object()) {
            for (const auto& [path, value] : it->items()) {
                ClassValues c;
                const auto def = value.find("default");
                c.wanders = def != value.end() && def->is_string() && def->get<std::string>() == "wander";
                c.bag.radius_min = number(value, "radius_min");
                c.bag.radius_max = number(value, "radius_max");
                c.bag.delay = number(value, "delay");
                c.bag.deviation = number(value, "deviation");
                c.bag.speed = number(value, "wander_speed");
                if (const auto answer = value.find("patrol"); answer != value.end() && answer->is_string())
                    c.patrol_answer = answer->get<std::string>();
                c.patrol_arrival = number(value, "patrol_arrival");
                c.patrol_speed = number(value, "patrol_speed");
                c.patrol_strategy = patrol_strategy_named(value, "patrol_strategy");
                out.classes_[path] = c;
            }
        }
        // Only the routes a creature can walk: the generator writes `waypoints` for a route that is not an encounter's.
        if (const auto it = root.find("routes"); it != root.end() && it->is_object()) {
            for (const auto& [key, value] : it->items()) {
                const auto points = value.find("waypoints");
                if (points == value.end() || !points->is_array() || points->size() < 2) continue;
                auto route = std::make_shared<PatrolRoute>();
                const uint64_t id = std::stoull(key);
                std::vector<double> pauses;
                if (const auto p = value.find("pauses"); p != value.end() && p->is_array())
                    for (const auto& pause : *p) pauses.push_back(pause.is_number() ? pause.get<double>() : 0.0);
                bool good = true;
                for (std::size_t i = 0; i < points->size() && good; ++i) {
                    const Json& xyz = (*points)[i];
                    good = xyz.is_array() && xyz.size() >= 2 && xyz[0].is_number() && xyz[1].is_number();
                    if (!good) break;
                    PatrolWaypoint w;
                    w.x_cm = xyz[0].get<double>();
                    w.y_cm = xyz[1].get<double>();
                    w.pause_sec = i < pauses.size() && std::isfinite(pauses[i]) && pauses[i] > 0 ? pauses[i] : 0.0;
                    if (xyz.size() >= 3 && xyz[2].is_number() && std::isfinite(xyz[2].get<double>())) w.z_cm = xyz[2].get<double>();
                    route->waypoints.push_back(w);
                }
                if (good) out.routes_[id] = std::move(route);
            }
        }
        if (const auto it = root.find("rows"); it != root.end() && it->is_object()) {
            for (const auto& [key, value] : it->items()) {
                Row row;
                const std::string b = value.value("behaviour", std::string("Default"));
                row.behaviour = b == "Wander"       ? Behaviour::Wander
                                : b == "Patrol"     ? Behaviour::Patrol
                                : b == "Stationary" ? Behaviour::Stationary
                                                    : Behaviour::Default;
                if (const auto r = value.find("route"); r != value.end() && r->is_string())
                    row.route = std::stoull(r->get<std::string>());
                if (const auto g = value.find("group"); g != value.end() && g->is_number_integer()) row.group = g->get<int>();
                if (const auto p = value.find("patrol"); p != value.end() && p->is_object()) {
                    RowPatrol patrol;
                    patrol.start = patrol_start_named(*p);
                    patrol.strategy = patrol_strategy_named(*p, "strategy");
                    patrol.arrival = number(*p, "arrival");
                    patrol.speed = number(*p, "patrol_speed");
                    row.patrol = patrol;
                }
                if (const auto w = value.find("wander"); w != value.end() && w->is_object()) {
                    row.wander.radius_min = number(*w, "radius_min");
                    row.wander.radius_max = number(*w, "radius_max");
                    // The row's `delay`, `deviation` and `wander_speed` (+0x5cc, +0x5d0, +0x5d4) are not read: EnterState
                    // protocol-ref does not copy them, the pause is the tree's Delay Task bound to Wander_Delay and the speed
                    // the tree's multiplier (docs/creature-ambient-walk.md "Row values"); the generator does not write them.
                    row.wander.angle = number(*w, "angle");
                    row.wander.strategy = strategy_named(*w);
                    if (const auto n = number(*w, "waypoints")) row.wander.waypoints = static_cast<int>(*n);
                }
                if (const auto p = value.find("parms"); p != value.end() && p->is_object()) {
                    row.parms.radius_min = parm_number(*p, "Wander_RadiusMin");
                    row.parms.radius_max = parm_number(*p, "Wander_RadiusMax");
                    row.parms.delay = parm_number(*p, "Wander_Delay");
                    row.parms.deviation = parm_number(*p, "Wander_DelayDeviation");
                    row.parms.speed = parm_number(*p, "Wander_SpeedMultiplier");
                    row.patrol_speed_parm = parm_number(*p, "Patrol_PathingSpeedMultiplier");
                    // ST_BogBrute state 8 "Ambush" and ST_Ooze state 10 "Dormant or Hanging" come before Wander in Idle
                    // Behaviors and stand while the flag is true (docs/creature-ambient-walk.md "Ambush and Dormant").
                    row.ambush = parm_flag(*p, "Ambush") || parm_flag(*p, "Dormant");
                }
                out.rows_[std::stoull(key)] = row;
            }
        }
        if (out.empty()) out.problem_ = file.string() + " holds no rows and no classes";
    } catch (const std::exception& e) {
        out = AmbientCatalog();
        out.problem_ = file.string() + ": " + e.what();
    }
    return out;
}

AmbientPlan AmbientCatalog::resolve(uint64_t population_guid, const std::string& class_path) const {
    AmbientPlan plan;
    // A placement the file has no row for stands: the file holds a row for every population_guid the loader can produce --
    // world.json's "monsters" and the species of its "areas" (tools/test_population_ambient.py pins it) -- so a creature
    // without one is not a population record at all: a dev-placed one (spawn_record 0, `stand_placed_creature`), a Lionguard Sentry or a
    // quest-spawned Cultist -- and nothing cited says it walks.
    const auto found = rows_.find(population_guid);
    if (found == rows_.end()) return plan;
    const Row& row = found->second;
    const auto c = classes_.find(class_path);
    const ClassValues* cls = c == classes_.end() ? nullptr : &c->second;

    if (row.ambush) return plan;   // the Ambush / Dormant state comes first and stands

    switch (row.behaviour) {
    case Behaviour::Stationary:  // stands in retail too, docs/creature-ambient-walk.md "Which creature does what"
        return plan;
    case Behaviour::Patrol:
        // Stands: in a patrol group (stage F), without a route it can walk, or with a class the file does not know.
        if (row.group != 0 || !row.route || !routes_.count(*row.route) || !cls) return plan;
        if (cls->patrol_answer != "wander") {   // a tree that answers wander takes the wander plan below
            if (const auto patrol = patrol_plan(row, cls)) return *patrol;
            return plan;
        }
        break;
    case Behaviour::Default:     // `default` on the class decides; no class, no answer
        if (!cls) return plan;
        [[fallthrough]];
    case Behaviour::Wander:
        // A class whose tree stands, or has none (the Hunting_* animals): nothing cited says how they move.
        if (cls && !cls->wanders) return plan;
        break;
    }

    const Override none;
    const Override& bag = cls ? cls->bag : none;
    // The row's tree parameter overrides, then the class's bag, then the plan's own defaults.
    const auto pick = [&](std::optional<double> Override::*field, double fallback) {
        if (row.parms.*field) return *(row.parms.*field);
        if (bag.*field) return *(bag.*field);
        return fallback;
    };
    const AmbientPlan defaults;
    plan.walks = true;
    // The row's own radii win over everything (EnterState protocol-ref copies them).
    plan.radius_min_cm = row.wander.radius_min ? *row.wander.radius_min : pick(&Override::radius_min, defaults.radius_min_cm);
    plan.radius_max_cm = row.wander.radius_max ? *row.wander.radius_max : pick(&Override::radius_max, defaults.radius_max_cm);
    plan.delay_s = pick(&Override::delay, defaults.delay_s);
    plan.deviation_s = pick(&Override::deviation, defaults.deviation_s);
    plan.speed_multiplier = pick(&Override::speed, defaults.speed_multiplier);
    if (row.wander.angle) plan.angle_deg = *row.wander.angle;
    if (row.wander.waypoints) plan.waypoints = *row.wander.waypoints;
    if (row.wander.strategy) plan.strategy = *row.wander.strategy;
    return plan;
}

std::optional<AmbientPlan> AmbientCatalog::patrol_plan(const Row& row, const ClassValues* cls) const {
    if (cls->patrol_answer != "patrol") return std::nullopt;
    AmbientPlan plan;
    plan.walks = true;
    plan.route = routes_.at(*row.route);
    // UAoCSTT_Patrol's constructor (protocol-ref): Closest, Reverse, arrival 100.
    constexpr double kCtorArrivalCm = 100;
    if (row.patrol) {
        // A row that overrides the task runs with its own values; a key it leaves out is the constructor's, not the class's
        // (design generator). The speed is its expression, 1.0 where that is empty (Patrol_108.c:214-241; that
        // the row's value reaches the task's +0x510 is INFERRED, structs.hpp:20181).
        plan.route_start = row.patrol->start.value_or(PatrolStartPoint::kClosest);
        plan.route_strategy = row.patrol->strategy.value_or(PatrolStrategy::kReverse);
        plan.arrival_cm = row.patrol->arrival.value_or(kCtorArrivalCm);
        plan.speed_multiplier = row.patrol->speed.value_or(1.0);
    } else {
        // Every other row: the class's tree (the generator resolved the task's binding or its literal), then the
        // constructor's; the speed takes the row's tree parameter first. That the bag's integer is the enum (Loop 1, Reverse 2) is INFERRED.
        plan.route_start = PatrolStartPoint::kClosest;
        plan.route_strategy = cls->patrol_strategy.value_or(PatrolStrategy::kReverse);
        plan.arrival_cm = cls->patrol_arrival.value_or(kCtorArrivalCm);
        if (row.patrol_speed_parm) plan.speed_multiplier = *row.patrol_speed_parm;
        else if (cls->patrol_speed) plan.speed_multiplier = *cls->patrol_speed;
    }
    if (plan.route_strategy == PatrolStrategy::kStop) return std::nullopt;   // no near row resolves to Stop
    return plan;
}

AmbientRule::AmbientRule(const AmbientPlan& plan, uint64_t seed) : plan_(plan), rng_(seed) {}

bool AmbientRule::start(const AmbientPoint& at) {
    route_.clear();
    chain_.clear();
    index_ = 0;
    back_ = false;
    if (!plan_.route || plan_.route->waypoints.size() < 2) return false;
    for (const auto& w : plan_.route->waypoints) route_.push_back({w.x_cm, w.y_cm, w.z_cm});
    if (plan_.route_start == PatrolStartPoint::kFirst) return true;
    double best = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < route_.size(); ++i) {
        const double d = std::hypot(route_[i].x - at.x, route_[i].y - at.y);
        if (d < best) {
            best = d;
            index_ = i;
        }
    }
    return true;
}

double AmbientRule::nearest_cm(const AmbientPoint& at) const {
    double best = std::numeric_limits<double>::infinity();
    for (const auto& p : route_) best = std::min(best, std::hypot(p.x - at.x, p.y - at.y));
    return best;
}

void AmbientRule::set_cursor(const Cursor& c) {
    index_ = c.index < route_.size() ? c.index : 0;
    back_ = c.reversing;
    turned_ = c.turned;
}

double AmbientRule::pause_at(std::size_t index) const {
    if (!plan_.route || index >= plan_.route->waypoints.size()) return 0;
    return plan_.route->waypoints[index].pause_sec;
}

std::vector<AmbientPoint> AmbientRule::chain() {
    chain_.clear();
    std::vector<AmbientPoint> points;
    const std::size_t n = route_.size();
    std::size_t i = index_ < n ? index_ : 0;
    bool back = back_;
    const PatrolStrategy strategy = walk_strategy();
    for (;;) {
        chain_.push_back({route_[i], {i, back, turned_}});
        points.push_back(route_[i]);
        if (pause_at(i) > 0) break;
        // The traversal's end: a Loop's last point, a Reverse's either end. The chain stops there, so one lap is one walk.
        const bool end = strategy == PatrolStrategy::kLoop ? i + 1 == n : (back ? i == 0 : i + 1 == n);
        if (end) break;
        const auto next = next_waypoint(strategy, static_cast<uint32_t>(n), static_cast<uint32_t>(i), back);
        i = next.index;
        back = next.reversing;
    }
    return points;
}

void AmbientRule::chain_cancelled(std::size_t left) {
    if (left == 0 || left > chain_.size()) return;
    const Cursor& at = chain_[chain_.size() - left].cursor;
    index_ = at.index;
    back_ = at.reversing;
}

void AmbientRule::step_from(const Cursor& at) {
    const auto next = next_waypoint(walk_strategy(), static_cast<uint32_t>(route_.size()), static_cast<uint32_t>(at.index),
                                    at.reversing);
    index_ = next.index;
    back_ = next.reversing;
}

PatrolStrategy AmbientRule::walk_strategy() const {
    return plan_.route_strategy == PatrolStrategy::kLoop && turned_ ? PatrolStrategy::kReverse : plan_.route_strategy;
}

double AmbientRule::end_chain(bool reached, std::size_t queued, double now_s, double started_s) {
    if (reached) {
        reached_since_fail_ = true;
        const Cursor last = chain_.back().cursor;
        lap_closed_ = last.index + 1 == route_.size();   // the next chain starts at 0 from the last point: a Loop's closing leg
        step_from(last);
        return pause_at(last.index);
    }
    const std::size_t failed = queued + 1 <= chain_.size() ? chain_.size() - 1 - queued : 0;
    // The count clears when a waypoint was reached since the last failure and 30 s have passed (a failed chain's own points
    // before the failed one are reached ones), or when this chain itself ran that long: it was no blocked leg's quick retry.
    const bool got_somewhere = reached_since_fail_ || failed > 0;
    const bool cleared = now_s - last_fail_s_ >= kFailureClearS;   // a reach this soon after a failure is the blocked leg's
    const bool long_walk = now_s - started_s >= kFailureClearS;
    if ((cleared && got_somewhere) || long_walk) failures_ = 0;
    ++failures_;
    reached_since_fail_ = false;
    last_fail_s_ = now_s;
    // Turn round (INFERRED, ours): a Loop becomes a Reverse; the cursor goes to the waypoint behind the failed one, walking the
    // other way. At a Reverse's end, or the first point of a route, there is none behind: the failed point stays the target.
    const Cursor at = chain_[failed].cursor;
    const std::size_t n = route_.size();
    const bool loop_closing = plan_.route_strategy == PatrolStrategy::kLoop && !turned_;
    if (loop_closing) turned_ = true;
    std::size_t behind = at.index;
    if (at.reversing) {
        if (at.index + 1 < n) behind = at.index + 1;
    } else if (at.index > 0) {
        behind = at.index - 1;
    } else if (loop_closing && lap_closed_) {   // the chain began at 0 coming from the last point
        behind = n - 1;   // a Loop's closing leg, from the last point round to 0; a first chain at 0 stays there, flipped
    }
    index_ = behind;
    back_ = !at.reversing;
    return failures_ >= 2 ? kRepeatFailWaitS : 0;
}

double AmbientRule::unit() { return static_cast<double>(rng_() >> 11) * (1.0 / 9007199254740992.0); }

void AmbientRule::start_generation(const AmbientPoint& pivot, const std::optional<AmbientPoint>& standing) {
    route_.clear();
    index_ = 0;   // protocol-ref: the first leg goes to waypoint 0 whatever the strategy
    back_ = false;
    gen_ = Generation();
    gen_.active = true;
    gen_.pivot = pivot;
    gen_.wanted = std::max(plan_.waypoints, 2);   // floor 2, docs/creature-ambient-walk.md "Wander"
    // The first check starts where the creature stands (#46, R3); the points are still drawn from the pivot's chain.
    gen_.from = pivot;   // Sequence: the point before, the next one is drawn from it, so a leg is as long as retail's
    gen_.at = standing.value_or(pivot);
    if (plan_.strategy != AmbientStrategy::Random) gen_.heading = unit() * 2 * std::numbers::pi;   // protocol-ref: a random yaw to start
}

AmbientRule::Generated AmbientRule::continue_generation(const AmbientPathCheck& path_clear,
                                                        const std::function<bool()>& may_try) {
    if (!gen_.active) return complete() ? Generated::Done : Generated::Failed;
    const bool random = plan_.strategy == AmbientStrategy::Random;
    while (static_cast<int>(gen_.points.size()) < gen_.wanted) {
        if (gen_.tries >= kTriesPerWaypoint) return give_up_generation();
        // The only place a generation pauses: before a try, never inside one (a try's draws and its checks stay together).
        if (may_try && !may_try()) return Generated::Paused;
        if (random ? try_random(path_clear) : try_sequence(path_clear)) {
            gen_.tries = 0;
            gen_.turned = false;
        } else {
            ++gen_.tries;
        }
    }
    // A Loop walks its last point back to its first: that leg must be walkable too (ours, INFERRED), from where the walk to
    // the last point ended.
    if (plan_.strategy == AmbientStrategy::Loop && path_clear && gen_.points.size() >= 2 &&
        !path_clear(gen_.at, gen_.points.front()))
        return give_up_generation();
    route_ = std::move(gen_.points);
    gen_ = Generation();
    return Generated::Done;
}

AmbientRule::Generated AmbientRule::give_up_generation() {
    route_.clear();
    gen_ = Generation();
    return Generated::Failed;
}

bool AmbientRule::try_random(const AmbientPathCheck& path_clear) {
    const double max = plan_.radius_max_cm;
    const double min = plan_.radius_min_cm;
    const AmbientPoint p{gen_.pivot.x + (unit() * 2 - 1) * max, gen_.pivot.y + (unit() * 2 - 1) * max};
    const double d = std::hypot(p.x - gen_.pivot.x, p.y - gen_.pivot.y);
    if (!(d > min && d < max)) return false;
    AmbientPoint accepted = p;
    AmbientPoint ended = accepted;   // with no check the leg ends on its point
    if (path_clear) {
        const auto end = path_clear(gen_.at, p);
        if (!end) return false;
        accepted.z_cm = end->z_cm;
        ended = *end;
    }
    gen_.points.push_back(accepted);
    gen_.at = ended;
    return true;
}

bool AmbientRule::try_sequence(const AmbientPathCheck& path_clear) {
    const double max = plan_.radius_max_cm;
    const double angle = plan_.angle_deg * std::numbers::pi / 180.0;
    const bool bounces = plan_.strategy == AmbientStrategy::OutAndBack;   // its legs are walked back as well
    const AmbientPoint& pivot = gen_.pivot;
    const double next_heading = gen_.heading + (unit() * 2 - 1) * angle;
    const double step = (kStepMin + (kStepMax - kStepMin) * unit()) * max;
    const AmbientPoint p{gen_.from.x + step * std::cos(next_heading), gen_.from.y + step * std::sin(next_heading)};
    if (std::hypot(p.x - pivot.x, p.y - pivot.y) <= max) {
        AmbientPoint accepted = p;
        AmbientPoint ended = accepted;   // with no check the leg ends on its point
        if (path_clear) {
            const auto end = path_clear(gen_.at, p);
            if (!end) return false;
            // OutAndBack walks 0..n-1 and back (protocol-ref), so the leg back to the point before must pass as well, from
            // the spot this walk ends on (R2, ours). The first point has no leg back. Exact at the turn only: the walker starts
            // the leg back from where the walk to the point after this one ended, up to 2x the arrival from here (accepted,
            // docs/creature-ambient-walk.md "Which points are valid").
            if (bounces && !gen_.points.empty() && !path_clear(*end, gen_.points.back())) return false;
            accepted.z_cm = end->z_cm;
            ended = *end;
        }
        gen_.points.push_back(accepted);
        gen_.from = accepted;
        gen_.at = ended;
        gen_.heading = next_heading;
        return true;
    }
    if (!gen_.turned && (std::hypot(gen_.from.x - pivot.x, gen_.from.y - pivot.y) > kTurnRoundAt * max ||
                         gen_.tries > kTurnRoundAfterTries)) {
        gen_.heading += std::numbers::pi;
        gen_.turned = true;
    }
    return false;
}

void AmbientRule::leg_done() {
    const std::size_t n = route_.size();
    if (n < 2) return;
    if (plan_.strategy == AmbientStrategy::Random) {
        index_ = std::min(n - 1, static_cast<std::size_t>(unit() * static_cast<double>(n)));
        return;
    }
    // Loop and OutAndBack are the patrol's Loop and Reverse (world/patrol_route.h).
    const auto step = next_waypoint(plan_.strategy == AmbientStrategy::Loop ? PatrolStrategy::kLoop : PatrolStrategy::kReverse,
                                    static_cast<uint32_t>(n), static_cast<uint32_t>(index_), back_);
    index_ = step.index;
    back_ = step.reversing;
}

namespace {
/// A patrol chain that lasted less than this (s) got nowhere. Ours, not retail's.
constexpr double kChainGotNowhereS = 0.5;
}  // namespace

double AmbientRule::next_retry_delay_s() { return std::max(next_delay_s(), kRetryFloorS); }

double AmbientRule::next_delay_s() {
    const double d = plan_.delay_s + (unit() * 2 - 1) * plan_.deviation_s;
    return std::max(d, 0.0);
}

bool AmbientWalkService::begin(uint64_t creature, const AmbientPlan& plan, const AmbientPoint& pivot, const AmbientPoint& at,
                               double now_s) {
    creatures_.erase(creature);
    const auto parked = parked_.find(creature);
    const std::optional<AmbientRule::Cursor> kept =
        parked == parked_.end() ? std::nullopt : std::optional<AmbientRule::Cursor>(parked->second);
    parked_.erase(creature);
    if (!plan.walks) return false;
    // A wander's first check starts where the sink says the creature stands when the route is built (R3,
    // `IAmbientWalkSink::standing`), not at `at`: only a patrol reads `at`, below.
    const auto it = creatures_.emplace(creature, Creature(plan, mix(seed_ ^ mix(creature)), pivot)).first;
    Creature& c = it->second;
    if (c.rule.patrols()) {
        // A patrol starts where the creature stands. A parked one keeps its waypoint and direction and is not asked the 50 m
        // again: the edge of view stopped it wherever it was (docs/creature-ambient-walk.md, "What the server does with a Patrol row").
        if (!c.rule.start(at) || (!kept && c.rule.nearest_cm(at) > AmbientRule::kJoinWithinCm)) {
            creatures_.erase(it);
            return false;
        }
        if (kept) c.rule.set_cursor(*kept);
        c.due_s = now_s;
        return true;
    }
    // No route yet and no check: the tick that finds the first leg due builds it, a few tries a pass (E4).
    c.due_s = now_s + c.rule.next_delay_s();
    return true;
}

AmbientRule::Generated AmbientWalkService::build_route(uint64_t creature, Creature& c, Pass& pass) {
    if (!c.rule.generating()) c.rule.start_generation(c.pivot, sink_.standing(creature));
    return c.rule.continue_generation(
        [&](const AmbientPoint& a, const AmbientPoint& b) { return sink_.path_clear(creature, a, b, c.rule.plan()); },
        [&] { return may_try(pass); });
}

bool AmbientWalkService::may_try(Pass& pass) {
    if (!clock_) return true;
    // The first try of a pass always runs, so even a budget of nothing goes forward one try a pass.
    if (pass.tries > 0 && clock_() - pass.started_s >= generation_budget_s_) return false;
    ++pass.tries;
    return true;
}

void AmbientWalkService::yield(uint64_t creature) {
    const auto it = creatures_.find(creature);
    if (it == creatures_.end() || it->second.state == State::Yielded) return;
    AmbientRule& rule = it->second.rule;
    // A patrol resumes at the waypoint it was walking to. A wander's leg that was cut starts its next route where the
    // creature stands then (R4, ours).
    if (it->second.state == State::Walking) {
        const std::size_t left = sink_.cancel_leg(creature);
        if (rule.patrols()) rule.chain_cancelled(left);
    }
    // A wander that was only waiting drops its route too: the fight moves the creature, and the route it holds was checked from
    // the spot it stood on when the route was built, so its first leg after the fight would be walked unchecked (#46, cause 3).
    if (!rule.patrols()) rule.drop_route();
    it->second.state = State::Yielded;
}

void AmbientWalkService::resume(uint64_t creature, double now_s) {
    const auto it = creatures_.find(creature);
    if (it == creatures_.end() || it->second.state != State::Yielded) return;
    it->second.state = State::Waiting;
    it->second.due_s = it->second.rule.patrols() ? now_s : now_s + it->second.rule.next_delay_s();
}

void AmbientWalkService::leg_ended(uint64_t creature, bool reached, double now_s, std::size_t queued) {
    const auto it = creatures_.find(creature);
    if (it == creatures_.end() || it->second.state != State::Walking) return;
    Creature& c = it->second;
    c.state = State::Waiting;
    if (c.rule.patrols()) {
        double wait = c.rule.end_chain(reached, queued, now_s, c.started_s);
        if (!reached) {
            const auto at = c.rule.cursor();
            spdlog::info("[AmbientWalk] creature {} turned round: its chain failed; next waypoint {}, {}{}, wait {} s", creature,
                         at.index, at.reversing ? "descending" : "ascending", at.turned ? " (a Loop now walked as a Reverse)" : "",
                         wait);
        }
        // A chain that got nowhere (a route inside its arrival distance ends on its first step) must not re-arrive at once,
        // each time with a reliable stop to the watchers: it waits the retry floor (the server's bound, not retail's).
        if (now_s - c.started_s < kChainGotNowhereS) wait = std::max(wait, AmbientRule::kRetryFloorS);
        c.due_s = now_s + wait;
        return;
    }
    if (reached) {
        c.rule.leg_done();
        c.due_s = now_s + c.rule.next_delay_s();
        return;
    }
    // A wander's leg that stopped (a wall, a first step refused, a walker lost): the route is dropped and built again at the next
    // leg due, from where the creature stands, so the leg after it is checked from the spot the stop left it on (R4, ours:
    // retail keeps its route, no +0x5f5 reset in Wander_108/111/GenWaypoints).
    c.rule.drop_route();
    c.due_s = now_s + c.rule.next_retry_delay_s();
}

void AmbientWalkService::leg_lost(uint64_t creature, double now_s) {
    const auto it = creatures_.find(creature);
    if (it == creatures_.end() || it->second.state != State::Walking) return;
    Creature& c = it->second;
    if (!c.rule.patrols()) {
        leg_ended(creature, false, now_s);
        return;
    }
    // Nothing known of how far it got: the cursor stays at the chain's start.
    c.state = State::Waiting;
    c.due_s = now_s;
}

void AmbientWalkService::drop_unwatched(uint64_t creature) {
    const auto it = creatures_.find(creature);
    if (it == creatures_.end()) return;
    // A living creature nobody watches: its leg goes with no word. A dead one's is the world's own to end (it sends the
    // reliable stop to the watchers it still has: a corpse must not slide on).
    const std::size_t left = sink_.cancel_leg(creature);
    AmbientRule& rule = it->second.rule;
    if (it->second.state == State::Walking) rule.chain_cancelled(left);
    if (rule.patrols()) parked_[creature] = rule.cursor();
    creatures_.erase(it);
}

void AmbientWalkService::sweep(double now_s) {
    for (const auto creature : creatures()) {
        if (!sink_.alive(creature)) {
            forget(creature);
            continue;
        }
        if (!sink_.watched(creature)) {
            drop_unwatched(creature);
            continue;
        }
        const bool busy = sink_.busy(creature);
        switch (creatures_.at(creature).state) {
        case State::Waiting:
            if (busy) yield(creature);
            break;
        case State::Walking:
            if (busy) yield(creature);
            else if (!sink_.has_leg(creature)) leg_lost(creature, now_s);
            break;
        case State::Yielded:
            if (!busy) resume(creature, now_s);
            break;
        }
    }
    tick(now_s);
}

void AmbientWalkService::tick(double now_s) {
    Pass pass;
    pass.started_s = clock_ ? clock_() : 0.0;
    // Id order, from `next_first_`: it moves only after a pass that ran out of budget (see the header).
    const auto first = creatures_.lower_bound(next_first_);
    for (auto it = first; it != creatures_.end(); ++it) tick_creature(it->first, it->second, now_s, pass);
    for (auto it = creatures_.begin(); it != first; ++it) tick_creature(it->first, it->second, now_s, pass);
    next_first_ = pass.next_first.value_or(0);
}

void AmbientWalkService::tick_creature(uint64_t id, Creature& c, double now_s, Pass& pass) {
    if (c.state != State::Waiting || now_s < c.due_s) return;
    if (c.rule.patrols()) {
        c.state = State::Walking;
        c.started_s = now_s;
        sink_.start_leg(id, c.rule.chain(), c.rule.plan().speed_multiplier, c.rule.plan().arrival_cm, true);
        return;
    }
    if (!c.rule.complete()) {
        const int tries_before = pass.tries;
        const auto built = build_route(id, c, pass);
        if (built == AmbientRule::Generated::Paused) {
            // Out of budget: it stays Waiting and due, and goes on next pass. The first creature to run out is the one the
            // next pass starts after (it had its turn); one that was refused with no try at all starts the next pass.
            if (!pass.next_first) pass.next_first = pass.tries > tries_before ? id + 1 : id;
            return;
        }
        if (built == AmbientRule::Generated::Failed) {
            c.due_s = now_s + c.rule.next_retry_delay_s();
            return;
        }
    }
    c.state = State::Walking;
    sink_.start_leg(id, {c.rule.next_target()}, c.rule.plan().speed_multiplier, c.rule.plan().arrival_cm, false);
}

std::vector<uint64_t> AmbientWalkService::creatures() const {
    std::vector<uint64_t> out;
    out.reserve(creatures_.size());
    for (const auto& entry : creatures_) out.push_back(entry.first);
    return out;
}

std::optional<AmbientWalkService::State> AmbientWalkService::state(uint64_t creature) const {
    const auto it = creatures_.find(creature);
    if (it == creatures_.end()) return std::nullopt;
    return it->second.state;
}

std::optional<std::size_t> AmbientWalkService::next_index(uint64_t creature) const {
    const auto it = creatures_.find(creature);
    if (it == creatures_.end() || !it->second.rule.complete()) return std::nullopt;
    return it->second.rule.next_index();
}

namespace {

double point_segment_dist_sq(double px, double py, double ax, double ay, double bx, double by) {
    const double dx = bx - ax;
    const double dy = by - ay;
    const double len_sq = dx * dx + dy * dy;
    double t = 0.0;
    if (len_sq > 0.0) {
        t = ((px - ax) * dx + (py - ay) * dy) / len_sq;
        t = std::clamp(t, 0.0, 1.0);
    }
    const double ex = px - (ax + t * dx);
    const double ey = py - (ay + t * dy);
    return ex * ex + ey * ey;
}

}  // namespace

void PatrolRouteIndex::add(uint64_t actor, const std::shared_ptr<const PatrolRoute>& route, bool loop) {
    if (entries_.count(actor)) remove(actor);
    if (!route || route->waypoints.size() < 2) return;
    Entry e;
    e.min_x = e.max_x = route->waypoints.front().x_cm;
    e.min_y = e.max_y = route->waypoints.front().y_cm;
    for (const auto& w : route->waypoints) {
        if (!std::isfinite(w.x_cm) || !std::isfinite(w.y_cm)) return;
        e.min_x = std::min(e.min_x, w.x_cm);
        e.max_x = std::max(e.max_x, w.x_cm);
        e.min_y = std::min(e.min_y, w.y_cm);
        e.max_y = std::max(e.max_y, w.y_cm);
    }
    e.route = route;
    e.loop = loop;
    e.cx0 = static_cast<int64_t>(std::floor(e.min_x / kCellCm));
    e.cx1 = static_cast<int64_t>(std::floor(e.max_x / kCellCm));
    e.cy0 = static_cast<int64_t>(std::floor(e.min_y / kCellCm));
    e.cy1 = static_cast<int64_t>(std::floor(e.max_y / kCellCm));
    for (int64_t cx = e.cx0; cx <= e.cx1; ++cx)
        for (int64_t cy = e.cy0; cy <= e.cy1; ++cy) cells_[cell_key(cx, cy)].push_back(actor);
    entries_.emplace(actor, std::move(e));
}

void PatrolRouteIndex::remove(uint64_t actor) {
    const auto it = entries_.find(actor);
    if (it == entries_.end()) return;
    const Entry& e = it->second;
    for (int64_t cx = e.cx0; cx <= e.cx1; ++cx) {
        for (int64_t cy = e.cy0; cy <= e.cy1; ++cy) {
            const auto cell = cells_.find(cell_key(cx, cy));
            if (cell == cells_.end()) continue;
            auto& bucket = cell->second;
            if (const auto pos = std::find(bucket.begin(), bucket.end(), actor); pos != bucket.end()) {
                *pos = bucket.back();
                bucket.pop_back();
            }
            if (bucket.empty()) cells_.erase(cell);
        }
    }
    entries_.erase(it);
}

bool PatrolRouteIndex::within_route(const Entry& e, double px, double py, double radius_cm) {
    if (px < e.min_x - radius_cm || px > e.max_x + radius_cm || py < e.min_y - radius_cm || py > e.max_y + radius_cm)
        return false;
    const double r2 = radius_cm * radius_cm;
    const auto& pts = e.route->waypoints;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i)
        if (point_segment_dist_sq(px, py, pts[i].x_cm, pts[i].y_cm, pts[i + 1].x_cm, pts[i + 1].y_cm) <= r2)
            return true;
    if (e.loop && pts.size() >= 2 &&
        point_segment_dist_sq(px, py, pts.back().x_cm, pts.back().y_cm, pts.front().x_cm, pts.front().y_cm) <= r2)
        return true;
    return false;
}

void PatrolRouteIndex::near_players(const std::vector<std::array<double, 2>>& players, double radius_cm,
                                    std::unordered_set<uint64_t>& out) const {
    out.clear();
    if (entries_.empty() || players.empty() || !(radius_cm > 0.0) || !std::isfinite(radius_cm)) return;
    const int64_t span = static_cast<int64_t>(std::ceil(radius_cm / kCellCm));
    for (const auto& p : players) {
        if (!std::isfinite(p[0]) || !std::isfinite(p[1])) continue;
        const int64_t cx = static_cast<int64_t>(std::floor(p[0] / kCellCm));
        const int64_t cy = static_cast<int64_t>(std::floor(p[1] / kCellCm));
        for (int64_t dx = -span; dx <= span; ++dx) {
            for (int64_t dy = -span; dy <= span; ++dy) {
                const auto cell = cells_.find(cell_key(cx + dx, cy + dy));
                if (cell == cells_.end()) continue;
                for (const uint64_t actor : cell->second) {
                    if (out.count(actor)) continue;
                    const auto it = entries_.find(actor);
                    if (it != entries_.end() && within_route(it->second, p[0], p[1], radius_cm)) out.insert(actor);
                }
            }
        }
    }
}

}  // namespace aoc::world
