#include "world/npc_ground_chase.h"

#include <algorithm>
#include <cmath>

namespace aoc::world {
namespace {

// How many trail points past the one it walks to a route carries, so a
// corner reached inside one step turns without a stop (`step_walk_path`).
constexpr std::size_t kRouteTail = 8;

/// One segment of a trail: the points [begin, end) of `GroundTrail::points()`.
struct Segment {
    uint32_t id = 0;
    std::size_t begin = 0, end = 0;
};

std::vector<Segment> segments_of(const std::deque<TrailPoint>& points) {
    std::vector<Segment> out;
    for (std::size_t i = 0; i < points.size(); ++i) {
        if (out.empty() || out.back().id != points[i].segment) out.push_back({points[i].segment, i, i});
        out.back().end = i + 1;
    }
    return out;
}

/// Flat distance from (px, py) to the line segment a-b, and where along it
/// (0 at a, 1 at b) the nearest point is.
double distance_to_segment(double px, double py, double ax, double ay, double bx, double by, double& t) {
    const double dx = bx - ax, dy = by - ay;
    const double length2 = dx * dx + dy * dy;
    t = length2 > 1e-9 ? std::clamp(((px - ax) * dx + (py - ay) * dy) / length2, 0.0, 1.0) : 0.0;
    return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
}

/// The vertical test of a blind hop: a floor `gap` above (negative: below)
/// the creature's own, `flat_cm` away over ground nobody walked. Its
/// placement's slack (`ChaseSelf::floor_slack_up_cm`) counts before the cap,
/// not after it: no blind hop ever rises more than `blind_rise_max_cm`.
bool fits_floor(double gap, double flat_cm, const ChaseSelf& self, const GroundChaseRule& rule,
                bool landscape_between) {
    if (landscape_between) return true;
    const double limit = std::min(rule.step_cm + rule.blind_grade * std::max(0.0, flat_cm), rule.blind_rise_max_cm);
    const double up = std::min(limit + std::max(0.0, self.floor_slack_up_cm), std::max(limit, rule.blind_rise_max_cm));
    return gap <= up && gap >= -limit;
}

/// The vertical test of a hop onto a point of a player's trail: a step,
/// and no blind grade. The trail is evidence of what can be walked, and of
/// what cannot -- a segment begins where the player jumped or fell more than
/// a step -- so a floor more than a step off is never joined by assuming a
/// slope that nobody walked (a crate, a ledge: they jumped up to it). With
/// `slack`, a placement's own slack above that (capped at
/// `blind_rise_max_cm`): the floor it really stands on may be that much
/// higher (`ChaseSelf::floor_slack_up_cm`).
bool fits_step(double gap, const ChaseSelf& self, const GroundChaseRule& rule, bool landscape_between, bool slack) {
    if (landscape_between) return true;
    const double step = std::max(0.0, rule.step_cm);
    const double up =
        slack ? std::min(step + std::max(0.0, self.floor_slack_up_cm), std::max(step, rule.blind_rise_max_cm)) : step;
    return gap <= up && gap >= -step;
}

}  // namespace

ChasePlan plan_chase(const ChaseSelf& self, const ChaseTarget& target, ChaseCursor& cursor,
                     const GroundChaseRule& rule, bool landscape_between) {
    ChasePlan plan;
    if (cursor.target != target.key) {
        cursor = ChaseCursor{};
        cursor.target = target.key;
    }
    const double own_floor = self.z - self.standing_cm;
    plan.own_floor_cm = own_floor;
    // How far short of a target on its own floor it stops: the tree's own
    // arrival, edge to edge, when it has one (`arrival_stop`), else 0.8 of
    // its reach from the centre.
    const double into = self.arrival_edge_cm ? arrival_stop(*self.arrival_edge_cm, self.radii_cm, 0).stop_cm
                                             : kChaseIntoReach * std::max(0.0, self.reach_cm);
    const auto flat_to = [&](double x, double y) { return std::hypot(x - self.x, y - self.y); };
    const auto fits = [&](double gap, double flat_cm) { return fits_floor(gap, flat_cm, self, rule, landscape_between); };
    // Where it stops short of a point `dz` above or below its own floor so
    // that it is inside its reach measured in three dimensions; a gap it
    // could never reach across stops it at the flat into-reach distance --
    // or, with the tree's arrival, with the two capsules touching.
    const auto approach_stop = [&](double dz) {
        if (self.arrival_edge_cm) return arrival_stop(*self.arrival_edge_cm, self.radii_cm, dz).stop_cm;
        return std::abs(dz) < into ? std::sqrt(std::max(0.0, into * into - dz * dz)) : into;
    };
    const auto at_floor = [&](double x, double y, double floor) { return WalkPoint{x, y, floor + self.standing_cm}; };
    const double flat = flat_to(target.x, target.y);
    const auto stand = [&](ChaseBlock block) {
        plan.way = ChaseWay::Stand;
        plan.block = block;
        plan.route.clear();
        plan.stop_short_cm = 0;
        plan.ends_at_target = false;
        return plan;
    };

    // 1. A rider: when both stand on the landscape's own heights, straight
    // across the ground (which settles every step across hills steeper than
    // `mounted_band_cm`, #957); otherwise after them on its own floor, height
    // held, or not at all (a gryphon overhead).
    if (target.mounted) {
        if (landscape_between && target.floor_cm) {
            plan.target_floor_cm = *target.floor_cm;
            plan.way = ChaseWay::Straight;
            plan.block = ChaseBlock::None;
            plan.route = {at_floor(target.x, target.y, *target.floor_cm)};
            plan.stop_short_cm = into;
            plan.ends_at_target = true;
            return plan;
        }
        const double rider_floor = target.z - kPlayerStandingHeightCm;
        plan.target_floor_cm = rider_floor;
        const double gap = rider_floor - own_floor;
        if (std::abs(gap) > rule.mounted_band_cm) return stand(ChaseBlock::Mounted);
        plan.way = ChaseWay::Ride;
        plan.route = {WalkPoint{target.x, target.y, self.z}};
        plan.stop_short_cm = approach_stop(gap);
        plan.ends_at_target = true;
        return plan;
    }

    // 2. Nobody knows what they stand on.
    if (!target.floor_cm) return stand(ChaseBlock::Airborne);
    const double target_floor = *target.floor_cm;
    plan.target_floor_cm = target_floor;
    const double gap = target_floor - own_floor;
    const ChaseBlock vertical = gap > 0 ? ChaseBlock::Above : ChaseBlock::Below;
    const auto straight = [&]() {
        plan.way = ChaseWay::Straight;
        plan.block = ChaseBlock::None;
        plan.route = {at_floor(target.x, target.y, target_floor)};
        plan.stop_short_cm = into;
        plan.ends_at_target = true;
        return plan;
    };
    // Up to a floor it cannot climb, height held, when it is close; standing
    // otherwise. `far` says why, for the log.
    const auto approach_or_stand = [&](ChaseBlock far) {
        if (flat <= rule.direct_cm) {
            plan.way = ChaseWay::Approach;
            plan.block = vertical;
            plan.route = {WalkPoint{target.x, target.y, self.z}};
            plan.stop_short_cm = approach_stop(gap);
            plan.ends_at_target = true;
            return plan;
        }
        return stand(far);
    };

    // 3. No trail to follow: straight at them when the floor fits, however
    // close. With a trail, even a close target is the trail's to decide
    // (below): the straight line is taken only where the trail clears it, so
    // a player a couple of metres off through a wall they walked round is
    // gone round to as well.
    const GroundTrail* trail = rule.follow_trail ? target.trail : nullptr;
    if (!trail || trail->points().empty()) {
        if (flat <= std::max({rule.blind_hop_cm, rule.direct_cm, into}) && fits(gap, flat)) return straight();
        if (rule.straight_without_walked_way && fits(gap, flat)) return straight();
        return approach_or_stand(fits(gap, flat) ? ChaseBlock::NoWalkedWay : vertical);
    }

    // 4. Their trail.
    const auto& points = trail->points();
    const auto segments = segments_of(points);
    // Whether each segment began where the player jumped or fell more than a
    // step from the one before it (world/ground_trail.h, `break_drop_cm`):
    // the trail's own word that its floor is not walked to from there. The
    // oldest segment kept says nothing either way.
    std::vector<bool> began_with_drop(segments.size(), false);
    for (std::size_t s = 1; s < segments.size(); ++s)
        began_with_drop[s] = std::abs(points[segments[s].begin].floor_cm - points[segments[s - 1].end - 1].floor_cm) >
                             rule.step_cm;
    const uint64_t front_seq = points.front().seq;
    const auto index_of = [&](uint64_t seq) { return static_cast<std::size_t>(seq - front_seq); };
    const auto segment = [&](uint32_t id) -> const Segment* {
        for (const auto& one : segments)
            if (one.id == id) return &one;
        return nullptr;
    };
    const uint32_t head_segment = points.back().segment;
    const auto flat_to_point = [&](const TrailPoint& p) { return flat_to(p.x_cm, p.y_cm); };
    // A point on a floor it could be walking now, near it.
    const auto on_its_floor = [&](const TrailPoint& p) {
        if (landscape_between) return true;
        const double d = flat_to_point(p);
        const double limit = rule.step_cm + rule.walk_grade * d;
        const double rise = p.floor_cm - own_floor;
        return rise <= limit + std::max(0.0, self.floor_slack_up_cm) && rise >= -limit;
    };
    // The newest segment (newer than `newer_than`, when given) with a point
    // within `blind_hop_cm` on a floor a step from its own (`fits_step`: no
    // blind grade), and the nearest such point on it. A segment with no such
    // point is never joined by assuming a slope up to it: they jumped up to
    // it, or walked up to it somewhere else. Only when no segment has one, a
    // creature still on its placement may take its slack as well -- but not
    // onto a segment that began with a jump or a fall.
    const auto join = [&](std::optional<uint32_t> newer_than, bool slack) {
        for (std::size_t s = segments.size(); s-- > 0;) {
            const auto& one = segments[s];
            if (newer_than && one.id <= *newer_than) break;
            if (slack && began_with_drop[s]) continue;
            std::optional<std::size_t> best;
            double best_flat = 0;
            for (std::size_t i = one.begin; i < one.end; ++i) {
                const double d = flat_to_point(points[i]);
                const double rise = points[i].floor_cm - own_floor;
                if (d > rule.blind_hop_cm || !fits_step(rise, self, rule, landscape_between, slack)) continue;
                if (!best || d <= best_flat) {
                    best = i;
                    best_flat = d;
                }
            }
            if (best) {
                cursor.segment = one.id;
                cursor.seq = points[*best].seq;
                cursor.joined = true;
                cursor.joining = true;
                return true;
            }
        }
        return false;
    };
    const auto rejoin = [&](std::optional<uint32_t> newer_than) {
        return join(newer_than, false) || (self.floor_slack_up_cm > 0 && join(newer_than, true));
    };

    bool valid = cursor.joined && cursor.seq >= front_seq && cursor.seq <= points.back().seq &&
                 points[index_of(cursor.seq)].segment == cursor.segment;
    if (valid) {
        // Still a hop from it, on a floor it can step to.
        const auto& at = points[index_of(cursor.seq)];
        const double d = flat_to_point(at);
        if (d > rule.blind_hop_cm || (d > rule.waypoint_cm && !fits(at.floor_cm - own_floor, d))) valid = false;
    }
    // On an older segment, a newer one it can reach now wins: they came
    // back down, or up a way it can follow.
    if (valid && cursor.segment != head_segment) rejoin(cursor.segment);
    if (!valid && !rejoin(std::nullopt)) {
        cursor.joined = false;
        cursor.joining = false;
        if (rule.straight_without_walked_way && fits(gap, flat)) return straight();
        return approach_or_stand(fits(gap, flat) ? ChaseBlock::NoWalkedWay : vertical);
    }

    const Segment& on = *segment(cursor.segment);
    const std::size_t last = on.end - 1;
    std::size_t ci = index_of(cursor.seq);
    // Reached: the latest point a little way ahead that it stands at now and
    // is level with or past along the trail -- past a loop in their path,
    // when it stands where the loop closes. A point still ahead of it is not
    // reached however near: the ground between is then what the line it
    // walks is checked against (`clear_line`, below), and a cursor that ran
    // ahead of the creature left that ground unchecked.
    const auto level_with = [&](std::size_t j) {
        if (j == last) return true;
        const auto& a = points[j];
        const auto& b = points[j + 1];
        const double dx = b.x_cm - a.x_cm, dy = b.y_cm - a.y_cm;
        return (self.x - a.x_cm) * dx + (self.y - a.y_cm) * dy >= 0;
    };
    const std::size_t window_end = std::min(last, ci + rule.lookahead);
    std::optional<std::size_t> reached;
    for (std::size_t j = ci; j <= window_end; ++j)
        if (flat_to_point(points[j]) <= rule.waypoint_cm && on_its_floor(points[j]) && level_with(j)) reached = j;
    if (reached) {
        ci = std::min(*reached + 1, last);
        cursor.joining = false;
    }
    // Passed: on the trail, a little beyond the point it was making for.
    while (ci < last) {
        const auto& a = points[ci];
        const auto& b = points[ci + 1];
        double t = 0;
        const double lateral = distance_to_segment(self.x, self.y, a.x_cm, a.y_cm, b.x_cm, b.y_cm, t);
        const double ab = std::hypot(b.x_cm - a.x_cm, b.y_cm - a.y_cm);
        if (!(ab > 1e-6 && t > 0 && lateral <= rule.corridor_cm && on_its_floor(b))) break;
        ++ci;
        cursor.joining = false;
    }
    cursor.seq = points[ci].seq;
    const double to_cursor = flat_to_point(points[ci]);
    if (to_cursor <= rule.waypoint_cm) cursor.joining = false;

    // Cut short from `from`: the farthest point (or the target itself, past
    // the head) whose straight line from here keeps every point it skips
    // inside the corridor and on the floor the line ramps through.
    const bool on_head = on.id == head_segment;
    const TrailPoint target_point{target.x, target.y, target_floor, 0, on.id};
    const auto endpoint = [&](std::size_t c) -> const TrailPoint& { return c <= last ? points[c] : target_point; };
    const auto clear_line = [&](std::size_t from, std::size_t c) {
        const auto& e = endpoint(c);
        for (std::size_t j = from; j < std::min(c, last + 1); ++j) {
            double t = 0;
            const double lateral =
                distance_to_segment(points[j].x_cm, points[j].y_cm, self.x, self.y, e.x_cm, e.y_cm, t);
            if (lateral > rule.corridor_cm) return false;
            if (!landscape_between) {
                const double ramp = own_floor + t * (e.floor_cm - own_floor);
                if (std::abs(points[j].floor_cm - ramp) > rule.step_cm) return false;
            }
        }
        return true;
    };
    struct Cut {
        std::size_t k = 0;
        bool to_target = false;
    };
    const auto cut_short = [&](std::size_t from) {
        Cut cut{from, false};
        const std::size_t k_max = std::min(last, from + rule.lookahead);
        const bool may_reach_target = on_head && k_max == last;
        for (std::size_t c = from + 1; c <= k_max + (may_reach_target ? 1 : 0); ++c) {
            if (!clear_line(from, c)) break;
            if (c > last) cut.to_target = true;
            else cut.k = c;
        }
        return cut;
    };
    // A loop in their path: a point a little past where the line ends that
    // comes back within `waypoint_cm` of a point the line already passes, on
    // its floor, after the trail went more than twice that away from it in
    // between. It would walk the loop to come back where it already was; it
    // goes on from where the loop closes instead.
    const auto loop_closes = [&](std::size_t from, std::size_t k) -> std::optional<std::size_t> {
        std::optional<std::size_t> found;
        const std::size_t end = std::min(last, from + rule.lookahead);
        for (std::size_t i = from; i <= k; ++i) {
            double farthest = 0;
            for (std::size_t j = i + 1; j <= end; ++j) {
                const double d = std::hypot(points[j].x_cm - points[i].x_cm, points[j].y_cm - points[i].y_cm);
                if (j > k && d <= rule.waypoint_cm && farthest > 2 * rule.waypoint_cm &&
                    std::abs(points[j].floor_cm - points[i].floor_cm) <= rule.step_cm && (!found || j > *found))
                    found = j;
                farthest = std::max(farthest, d);
            }
        }
        return found;
    };
    auto cut = cut_short(ci);
    if (!cut.to_target)
        if (const auto closes = loop_closes(ci, cut.k)) {
            ci = *closes;
            cursor.seq = points[ci].seq;
            cut = cut_short(ci);
        }
    const std::size_t k = cut.k;
    const bool to_target = cut.to_target;
    const double to_first = flat_to_point(points[ci]);

    if (to_target) {
        plan.route = {at_floor(target.x, target.y, target_floor)};
        plan.stop_short_cm = into;
        plan.ends_at_target = true;
        plan.trail_points_ahead = 0;
    } else {
        const std::size_t tail_end = std::min(last, k + kRouteTail);
        for (std::size_t j = k; j <= tail_end; ++j)
            plan.route.push_back(at_floor(points[j].x_cm, points[j].y_cm, points[j].floor_cm));
        if (on_head && tail_end == last) {
            plan.route.push_back(at_floor(target.x, target.y, target_floor));
            plan.stop_short_cm = into;
            plan.ends_at_target = true;
        } else {
            plan.stop_short_cm = 0;
            plan.ends_at_target = false;
        }
        plan.trail_points_ahead = last - k + 1;
    }

    // A trail ahead far longer than the straight line to them (stage 3 M4,
    // SERVER): the live log of 2026-10-03 22:51:42 had a goblin follow 375
    // walked points -- some 187 m -- to a player 19.9 m away, the long loop
    // they had kited it round. More than `max_detour_ratio` times the
    // straight line, and more than `blind_hop_cm` longer than it, it goes
    // straight, where a blind hop could step to their floor: a way round a
    // wall a few metres off is never that much longer, and is still walked.
    if (on_head && !to_target && rule.max_detour_ratio > 0 && fits(gap, flat)) {
        double ahead = flat_to_point(points[k]);
        for (std::size_t j = k; j < last; ++j)
            ahead += std::hypot(points[j + 1].x_cm - points[j].x_cm, points[j + 1].y_cm - points[j].y_cm);
        ahead += std::hypot(target.x - points[last].x_cm, target.y - points[last].y_cm);
        if (ahead > rule.max_detour_ratio * flat && ahead - flat > rule.blind_hop_cm) {
            plan.trail_points_ahead = 0;
            return straight();
        }
    }

    if (!on_head) {
        // An older segment: walked to where it ends, and no further.
        plan.way = ChaseWay::PartialTrail;
        plan.block = fits(gap, flat) ? ChaseBlock::NoWalkedWay : vertical;
    } else if (to_target) {
        // The straight line to them, which their trail clears.
        plan.way = ChaseWay::Straight;
        plan.block = ChaseBlock::None;
    } else if (k == ci && cursor.joining && to_first > rule.waypoint_cm) {
        // Its first leg is the blind hop onto the trail itself.
        plan.way = ChaseWay::JoinTrail;
        plan.block = ChaseBlock::None;
    } else {
        plan.way = ChaseWay::Trail;
        plan.block = ChaseBlock::None;
    }
    return plan;
}

double grounded_hop_z_cm(const ChaseSelf& self, const ChaseTarget& target, const GroundChaseRule& rule,
                         bool landscape_between) {
    if ((target.mounted && !landscape_between) || !target.floor_cm) return self.z;
    const double gap = *target.floor_cm - (self.z - self.standing_cm);
    const double flat = std::hypot(target.x - self.x, target.y - self.y);
    if (!fits_floor(gap, flat, self, rule, landscape_between)) return self.z;
    return *target.floor_cm + self.standing_cm;
}

double placement_floor_slack_cm(double home_x, double home_y, double home_z, double x, double y, double z,
                                double standing_cm, std::optional<double> ground_at_home_cm) {
    if (!(standing_cm > 0)) return 0.0;
    if (!(std::abs(home_z - z) < 1.0) || !(std::hypot(home_x - x, home_y - y) <= kPlacementSlackRadiusCm)) return 0.0;
    if (ground_at_home_cm && std::abs(home_z - standing_cm - *ground_at_home_cm) < 1.0) return 0.0;
    return standing_cm;
}

const char* describe_way(ChaseWay way) {
    switch (way) {
    case ChaseWay::Straight: return "straight";
    case ChaseWay::Trail: return "by their trail";
    case ChaseWay::JoinTrail: return "onto their trail";
    case ChaseWay::Ride: return "after their mount";
    case ChaseWay::PartialTrail: return "to where their walked ground ends";
    case ChaseWay::Approach: return "up to them, height held";
    case ChaseWay::Stand: return "standing";
    case ChaseWay::Navmesh: return "by the navmesh";
    }
    return "?";
}

}  // namespace aoc::world
