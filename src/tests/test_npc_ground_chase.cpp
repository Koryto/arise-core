// The grounded chase (world/npc_ground_chase.h): where a creature walks, and
// at what height, when all the ground it knows is its own floor and the
// floors a player walked (docs/creature-ai.md). Every case checks the
// never-fly rule -- each point of a route stands at a trail point's floor,
// the target's own grounded floor, or the creature's own height -- and the
// walks are stepped with the server's own multi-leg walk
// (`step_walk_path`) to show a creature never rises off the walked ground.
#undef NDEBUG
#include "world/npc_ground_chase.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <deque>
#include <vector>

using namespace aoc::world;

namespace {

constexpr double kStand = kPlayerStandingHeightCm;   // a player's z over their floor
constexpr double kGoblinStand = 146;                 // 1.5 x 96 + 2

/// The player walks a polyline on given floors, a move every 10 cm,
/// grounded, 30 moves a second.
struct Walker {
    GroundTrail trail;
    GroundTrailRule rule;
    double t = 0, x = 0, y = 0, floor = 0;

    void at(double x0, double y0, double floor0) {
        x = x0;
        y = y0;
        floor = floor0;
        trail.observe(x, y, floor + kStand, true, t, rule);
    }
    void to(double x1, double y1, double floor1) {
        const double length = std::hypot(x1 - x, y1 - y);
        const int steps = std::max(1, static_cast<int>(std::ceil(length / 10)));
        const double x0 = x, y0 = y, f0 = floor;
        for (int i = 1; i <= steps; ++i) {
            const double s = static_cast<double>(i) / steps;
            x = x0 + (x1 - x0) * s;
            y = y0 + (y1 - y0) * s;
            floor = f0 + (floor1 - f0) * s;
            t += 1.0 / 30;
            trail.observe(x, y, floor + kStand, true, t, rule);
        }
    }
    void jump_to(double x1, double y1, double floor1) {
        t += 1.0 / 30;
        trail.observe((x + x1) / 2, (y + y1) / 2, std::max(floor, floor1) + kStand + 80, false, t, rule);
        t += 0.3;
        x = x1;
        y = y1;
        floor = floor1;
        trail.observe(x, y, floor + kStand, true, t, rule);
    }
    ChaseTarget target(const char* key = "p") const {
        ChaseTarget out;
        out.key = key;
        out.x = x;
        out.y = y;
        out.z = floor + kStand;
        out.floor_cm = floor;
        out.trail = &trail;
        return out;
    }
};

ChaseSelf creature(double x, double y, double floor, double reach = 250, double standing = kGoblinStand) {
    ChaseSelf self;
    self.x = x;
    self.y = y;
    self.z = floor + standing;
    self.standing_cm = standing;
    self.reach_cm = reach;
    return self;
}

/// The never-fly rule, for one plan.
void grounded(const ChasePlan& plan, const ChaseSelf& self, const ChaseTarget& target) {
    for (const auto& point : plan.route) {
        bool known = point.z == self.z || (target.floor_cm && point.z == *target.floor_cm + self.standing_cm);
        if (!known && target.trail)
            for (const auto& p : target.trail->points())
                if (point.z == p.floor_cm + self.standing_cm) { known = true; break; }
        assert(known && "every route point stands on a known floor or holds its height");
    }
}

/// Steps a chase the way the server does: plan, walk the route for one
/// 16 ms tick at 600 cm/s, plan again. `check` sees the creature after
/// each step. Returns whether it arrived (its plan's stop reached, ending
/// at the target).
template <typename Check>
bool chase(ChaseSelf& self, const ChaseTarget& target, ChaseCursor& cursor, const GroundChaseRule& rule, int ticks,
           Check check, ChasePlan* last_plan = nullptr) {
    for (int i = 0; i < ticks; ++i) {
        const auto plan = plan_chase(self, target, cursor, rule, false);
        grounded(plan, self, target);
        if (last_plan) *last_plan = plan;
        if (plan.route.empty()) return false;
        const auto& goal = plan.route.front();
        if (plan.route.size() == 1 && std::hypot(goal.x - self.x, goal.y - self.y) <= plan.stop_short_cm + 1)
            return plan.ends_at_target;
        // The walk the server starts (`grounded_chase`): its own stop is the
        // plan's when the route is one leg, nothing when more follow.
        std::deque<WalkPoint> rest(plan.route.begin() + 1, plan.route.end());
        NpcWalk walk = start_walk(self.x, self.y, self.z, goal.x, goal.y, 600, 30,
                                  rest.empty() ? plan.stop_short_cm : 0.0, 0);
        walk.slope = true;
        aim_walk(walk, goal.x, goal.y, goal.z);
        step_walk_path(walk, rest, plan.stop_short_cm, 0.016);
        self.x = walk.x;
        self.y = walk.y;
        self.z = walk.z;
        check(self, plan, cursor);
    }
    return false;
}

const auto nothing = [](const ChaseSelf&, const ChasePlan&, const ChaseCursor&) {};

}  // namespace

int main() {
    const GroundChaseRule rule;
    const double F = 5000;
    {
        // Flat ground: the player walked straight away and stands 10 m off.
        // The trail lies on the line, so the corridor lets it cut straight
        // to them, on their floor.
        Walker p;
        p.at(100, 0, F);
        p.to(1000, 0, F);
        auto self = creature(0, 0, F);
        ChaseCursor cursor;
        const auto target = p.target();
        const auto plan = plan_chase(self, target, cursor, rule, false);
        grounded(plan, self, target);
        assert(plan.way == ChaseWay::Trail || plan.way == ChaseWay::Straight);
        assert(plan.reachable() && plan.ends_at_target);
        assert(plan.route.size() == 1 && plan.route[0].x == 1000 && plan.route[0].z == F + kGoblinStand);
        assert(std::abs(plan.stop_short_cm - 0.8 * 250) < 1e-9);
        assert(chase(self, target, cursor, rule, 400, nothing));
        assert(self.z == F + kGoblinStand);
        std::printf("  [ok] flat ground: straight down their trail to them\n");
    }
    {
        // Two metres off on its own floor: straight, stopping 0.8 of its reach in.
        Walker p;
        p.at(200, 0, F);
        auto self = creature(0, 0, F);
        ChaseCursor cursor;
        const auto plan = plan_chase(self, p.target(), cursor, rule, false);
        assert(plan.way == ChaseWay::Straight && plan.stop_short_cm == 0.8 * 250);
        std::printf("  [ok] 2 m away on its floor: straight, into 0.8 of its reach\n");
    }
    {
        // A ledge 400 cm up that they jumped onto: two segments. It walks to
        // where they jumped from and no further, and never rises.
        Walker p;
        p.at(100, 0, F);
        p.to(500, 0, F);
        p.jump_to(560, 0, F + 400);
        p.to(800, 0, F + 400);
        assert(p.trail.points().front().segment != p.trail.points().back().segment);
        auto self = creature(0, 0, F);
        ChaseCursor cursor;
        const auto target = p.target();
        ChasePlan plan = plan_chase(self, target, cursor, rule, false);
        grounded(plan, self, target);
        assert(plan.way == ChaseWay::PartialTrail && plan.block == ChaseBlock::Above && !plan.reachable());
        for (const auto& point : plan.route) assert(point.z <= F + kGoblinStand + rule.step_cm);
        const bool arrived = chase(self, target, cursor, rule, 400, [&](const ChaseSelf& s, const ChasePlan&,
                                                                        const ChaseCursor&) {
            assert(s.z == F + kGoblinStand);
        }, &plan);
        assert(!arrived);
        assert(std::abs(self.x - 500) < 1 && self.z == F + kGoblinStand);
        assert(plan.way == ChaseWay::PartialTrail && !plan.reachable());
        std::printf("  [ok] a ledge they jumped onto: to the jump-off point, block Above, never rising\n");
    }
    {
        // The same ledge up a walked ramp: one segment. It climbs the ramp
        // point by point, and no cut-short skips it.
        Walker p;
        p.at(100, 0, F);
        p.to(500, 0, F);
        p.to(900, 0, F + 400);
        p.to(1200, 0, F + 400);
        for (const auto& point : p.trail.points()) assert(point.segment == p.trail.points().front().segment);
        auto self = creature(0, 0, F);
        ChaseCursor cursor;
        const auto target = p.target();
        const auto first = plan_chase(self, target, cursor, rule, false);
        assert(first.reachable());
        // Cut short no further than a step's worth up the ramp's foot.
        assert(first.route.front().x <= 560 && first.route.front().z <= F + rule.step_cm + kGoblinStand);
        const bool arrived = chase(self, target, cursor, rule, 1000, [&](const ChaseSelf& s, const ChasePlan&,
                                                                         const ChaseCursor&) {
            const double floor = s.z - kGoblinStand;
            const double walked = s.x <= 500 ? F : s.x >= 900 ? F + 400 : F + (s.x - 500);
            assert(floor <= walked + rule.step_cm + 1e-6 && "never more than a step above the ramp it walks");
        });
        assert(arrived && std::abs(self.z - (F + 400 + kGoblinStand)) < 1e-6);
        std::printf("  [ok] a walked ramp: climbed point by point, never cut across\n");
    }
    {
        // An L round a corner (a wall in the crook): the corridor keeps the
        // corner, and the creature never cuts across the inside.
        Walker p;
        p.at(100, 0, F);
        p.to(1000, 0, F);
        p.to(1000, 1000, F);
        auto self = creature(0, 0, F);
        ChaseCursor cursor;
        const auto target = p.target();
        const auto first = plan_chase(self, target, cursor, rule, false);
        assert(first.route.front().y <= rule.corridor_cm && first.route.front().x <= 1000 + 1e-9);
        const bool arrived = chase(self, target, cursor, rule, 1000, [&](const ChaseSelf& s, const ChasePlan&,
                                                                         const ChaseCursor&) {
            assert(!(s.x < 1000 - rule.corridor_cm && s.y > rule.corridor_cm) && "never inside the corner");
        });
        assert(arrived);
        std::printf("  [ok] an L-shaped trail keeps its corner\n");
    }
    {
        // A loop in their path: walked past, not round, and the cursor never
        // moves back along the segment.
        Walker p;
        p.at(100, 0, F);
        p.to(500, 0, F);
        for (int i = 1; i <= 36; ++i) {
            const double a = -3.14159265358979 / 2 + i * 2 * 3.14159265358979 / 36;
            p.to(500 + 150 * std::cos(a), 150 + 150 * std::sin(a), F);
        }
        p.to(1200, 0, F);
        auto self = creature(0, 0, F);
        ChaseCursor cursor;
        const auto target = p.target();
        uint64_t last_seq = 0;
        double highest = 0;
        const bool arrived = chase(self, target, cursor, rule, 1000, [&](const ChaseSelf& s, const ChasePlan&,
                                                                         const ChaseCursor& c) {
            assert(c.seq >= last_seq && "the cursor never moves back");
            last_seq = c.seq;
            highest = std::max(highest, s.y);
        });
        assert(arrived);
        assert(highest < rule.corridor_cm && "the loop is skipped");
        std::printf("  [ok] a loop in the trail is skipped and the cursor never moves back\n");
    }
    {
        // A gryphon's rider at z 10153 over bandits at about 5360 (Kraken's
        // Belly, live 2026-10-03): it stands.
        auto self = creature(-1858100, 713364, 5374.47 - 98, 400, 98);
        ChaseTarget rider;
        rider.key = "p";
        rider.x = -1857000;
        rider.y = 714000;
        rider.z = 10153;
        rider.mounted = true;
        ChaseCursor cursor;
        const auto plan = plan_chase(self, rider, cursor, rule, false);
        assert(plan.way == ChaseWay::Stand && plan.block == ChaseBlock::Mounted && plan.route.empty());
        // A horse's rider on its own floor: ridden after, height held.
        rider.z = self.z - 98 + kStand + 30;
        const auto ride = plan_chase(self, rider, cursor, rule, false);
        assert(ride.way == ChaseWay::Ride && ride.reachable());
        assert(ride.route.size() == 1 && ride.route[0].z == self.z);
        // A grounded mount riding up or down a slope steeper than mounted_band_cm
        // (250 cm) where both creature and rider stand on the landscape (#957):
        // straight to their floor rather than stalling under ChaseBlock::Mounted.
        for (const double dz : {600.0, -600.0}) {
            ChaseTarget hillside = rider;
            hillside.floor_cm = (self.z - 98) + dz;
            hillside.z = *hillside.floor_cm + kStand;
            ChaseCursor hill_cursor;
            const auto without_landscape = plan_chase(self, hillside, hill_cursor, rule, false);
            assert(without_landscape.way == ChaseWay::Stand && without_landscape.block == ChaseBlock::Mounted);
            const auto with_landscape = plan_chase(self, hillside, hill_cursor, rule, true);
            grounded(with_landscape, self, hillside);
            assert(with_landscape.way == ChaseWay::Straight && with_landscape.block == ChaseBlock::None);
            assert(with_landscape.reachable() && with_landscape.ends_at_target);
            assert(with_landscape.route.size() == 1 &&
                   std::abs(with_landscape.route[0].z - (*hillside.floor_cm + 98)) < 1e-9);
            assert(std::abs(grounded_hop_z_cm(self, hillside, rule, true) - (*hillside.floor_cm + 98)) < 1e-9);
            assert(grounded_hop_z_cm(self, hillside, rule, false) == self.z);
        }
        std::printf("  [ok] a gryphon rider overhead: stands; a horse rider on its floor or landscape slope: chased\n");
    }
    {
        // In the air past the grace: nothing known, it stands.
        auto self = creature(0, 0, F);
        ChaseTarget falling;
        falling.key = "p";
        falling.x = 500;
        falling.z = F + 900;
        ChaseCursor cursor;
        const auto plan = plan_chase(self, falling, cursor, rule, false);
        assert(plan.way == ChaseWay::Stand && plan.block == ChaseBlock::Airborne);
        std::printf("  [ok] airborne past the grace: stands\n");
    }
    {
        // No trail, 10 m away, 300 cm up: no hop climbs that. It stands.
        auto self = creature(0, 0, F);
        ChaseTarget high;
        high.key = "p";
        high.x = 1000;
        high.z = F + 300 + kStand;
        high.floor_cm = F + 300;
        ChaseCursor cursor;
        const auto plan = plan_chase(self, high, cursor, rule, false);
        assert(plan.way == ChaseWay::Stand && plan.block == ChaseBlock::Above);
        // 2.5 m away, 150 up: up to them with its height held, stopped where
        // the height between them still leaves it in reach.
        high.x = 250;
        high.z = F + 150 + kStand;
        high.floor_cm = F + 150;
        const auto near = plan_chase(self, high, cursor, rule, false);
        assert(near.way == ChaseWay::Approach && near.block == ChaseBlock::Above && !near.reachable());
        assert(near.route.size() == 1 && near.route[0].z == self.z);
        assert(std::abs(near.stop_short_cm - std::sqrt(200.0 * 200.0 - 150.0 * 150.0)) < 1e-9);
        // Its lunge holds its height for the high one.
        assert(grounded_hop_z_cm(self, high, rule, false) == self.z);
        high.floor_cm = F + 20;
        assert(grounded_hop_z_cm(self, high, rule, false) == F + 20 + kGoblinStand);
        // With the landscape's own heights under both, no vertical test: the
        // terrain settles every step.
        high.x = 1000;
        high.floor_cm = F + 300;
        const auto terrain = plan_chase(self, high, cursor, rule, true);
        assert(terrain.way == ChaseWay::Straight && terrain.route[0].z == F + 300 + kGoblinStand);
        std::printf("  [ok] no trail: stands short of a climb, approaches a near one, terrain skips the test\n");
    }
    {
        // follow_trail off: straight only, and still grounded.
        Walker p;
        p.at(100, 0, F);
        p.to(500, 0, F);
        p.to(500, 900, F);
        GroundChaseRule straight_only = rule;
        straight_only.follow_trail = false;
        auto self = creature(0, 0, F);
        ChaseCursor cursor;
        const auto target = p.target();
        const auto plan = plan_chase(self, target, cursor, straight_only, false);
        grounded(plan, self, target);
        assert(plan.way == ChaseWay::Straight && plan.route.size() == 1 && plan.route[0].x == 500 &&
               plan.route[0].y == 900);
        std::printf("  [ok] trail following off: straight, grounded\n");
    }
    {
        // A creature still where its placement stood it, whose z sits under
        // its standing height (a goblin placed 1 cm over the ground): the
        // slack lets it step up onto the floor it really stands on.
        Walker p;
        p.at(200, 0, F);
        p.to(260, 0, F);
        auto self = creature(0, 0, F - 145);
        ChaseCursor cursor;
        const auto stuck = plan_chase(self, p.target(), cursor, rule, false);
        assert(!stuck.reachable());
        self.floor_slack_up_cm = kGoblinStand;
        ChaseCursor fresh;
        const auto plan = plan_chase(self, p.target(), fresh, rule, false);
        assert(plan.reachable() && plan.route.back().z == F + kGoblinStand);
        std::printf("  [ok] a placement under its standing height steps up onto its real floor\n");
    }
    {
        // Kraken's Belly (live, 2026-10-03): bandits at z 5341 to 5378, a
        // player walking its two floors -- moves at z 5306 below and 5372
        // above, 66 cm apart, up a walked ramp. A bandit (standing 98, as a
        // player) joins and follows, and never leaves the walked floors.
        Walker p;
        const double low = 5306 - kStand, high = 5372 - kStand;
        p.at(-1858600, 714150, low);
        p.to(-1858240, 714370, low);
        p.to(-1858070, 714360, low);
        p.to(-1857880, 714340, high);
        p.to(-1857575, 714300, high);
        auto self = creature(-1858100.49, 713363.78, 5374.47 - 98, 400, 98);
        ChaseCursor cursor;
        const auto target = p.target();
        const bool arrived = chase(self, target, cursor, rule, 2000, [&](const ChaseSelf& s, const ChasePlan& plan,
                                                                         const ChaseCursor&) {
            assert(plan.reachable());
            assert(s.z >= low + 98 - 1e-6 && s.z <= 5374.47 + 1e-6);
        });
        assert(arrived && std::abs(self.z - (high + 98)) < 1e-6);
        std::printf("  [ok] Kraken's Belly: a bandit joins, follows both floors, and stays on them\n");
    }
    {
        // A crate 200 cm up that they jumped onto from the floor (review,
        // 2026-10-03). A creature 3, 6 or 7 m from it -- 6 m and more is
        // where 50 cm plus 0.25 per cm first reaches 200 -- never joins the
        // crate's segment: that segment was cut off precisely because the
        // step up was more than anybody walks. It walks to where they jumped
        // from and stops there, never rising.
        for (const double off : {300.0, 600.0, 700.0}) {
            Walker p;
            p.at(-1000, 0, F);
            p.to(0, 0, F);
            p.jump_to(60, 0, F + 200);
            p.to(200, 0, F + 200);
            auto self = creature(100, -off, F);
            ChaseCursor cursor;
            const auto target = p.target();
            ChasePlan plan;
            const bool arrived = chase(self, target, cursor, rule, 1000, [&](const ChaseSelf& s, const ChasePlan& now,
                                                                             const ChaseCursor&) {
                assert(s.z == F + kGoblinStand && "never rises toward the crate");
                assert(now.way == ChaseWay::PartialTrail && !now.reachable());
            }, &plan);
            assert(!arrived && plan.way == ChaseWay::PartialTrail && plan.block == ChaseBlock::Above);
            assert(std::hypot(self.x, self.y) < 1 && self.z == F + kGoblinStand);
        }
        std::printf("  [ok] a crate they jumped onto: never joined from any distance, never risen to\n");
    }
    {
        // A building between two walks (review, 2026-10-03): they walked
        // along its outside at y 0, round its end at x 1100, back along its
        // inside at y 200, and stand at (700, 200). A creature on the outside
        // anywhere along it -- even 2 or 2.8 m from them through the wall --
        // goes round by their trail, and never through the wall at y 100.
        Walker p;
        p.at(0, 0, F);
        p.to(1100, 0, F);
        p.to(1100, 200, F);
        p.to(700, 200, F);
        const auto target = p.target();
        const auto in_wall = [&](double x, double y) {
            return y > rule.corridor_cm && y < 200 - rule.corridor_cm && x < 1100 - rule.corridor_cm;
        };
        for (const double x : {200.0, 400.0, 500.0, 600.0, 700.0}) {
            auto self = creature(x, 0, F, 150);
            ChaseCursor cursor;
            const auto plan = plan_chase(self, target, cursor, rule, false);
            grounded(plan, self, target);
            assert(plan.reachable() && !plan.route.empty());
            const auto& first = plan.route.front();
            assert((first.y <= rule.corridor_cm || first.x >= 1100 - rule.corridor_cm) && "round, not through");
            if (x != 500) continue;
            const bool arrived = chase(self, target, cursor, rule, 2000, [&](const ChaseSelf& s, const ChasePlan&,
                                                                             const ChaseCursor&) {
                assert(!in_wall(s.x, s.y) && "never through the wall");
            });
            assert(arrived && self.y > 200 - 1e-6 - rule.corridor_cm);
        }
        std::printf("  [ok] a wall they walked round: round it from every distance, never through it\n");
    }
    {
        // A placement's slack never takes a blind hop past
        // `blind_rise_max_cm` (review, 2026-10-03): a goblin still on its
        // placement, a player on a 3 m ledge 5 m off. 50 + 125 + its 146 of
        // slack is 321, which used to clear the 300; capped at 250, it does
        // not -- no trail to follow, a trail with the ledge jumped onto, or
        // a lunge.
        auto self = creature(150, -500, F);
        self.floor_slack_up_cm = kGoblinStand;
        ChaseTarget ledge;
        ledge.key = "p";
        ledge.x = 150;
        ledge.z = F + 300 + kStand;
        ledge.floor_cm = F + 300;
        ChaseCursor cursor;
        const auto blind = plan_chase(self, ledge, cursor, rule, false);
        assert(blind.way == ChaseWay::Stand && blind.block == ChaseBlock::Above);
        assert(grounded_hop_z_cm(self, ledge, rule, false) == self.z);
        Walker p;
        p.at(-1000, 0, F);
        p.to(0, 0, F);
        p.jump_to(60, 0, F + 300);
        p.to(300, 0, F + 300);
        const auto target = p.target();
        ChaseCursor fresh;
        const auto plan = plan_chase(self, target, fresh, rule, false);
        grounded(plan, self, target);
        assert(plan.way == ChaseWay::PartialTrail && !plan.reachable());
        for (const auto& point : plan.route) assert(point.z == F + kGoblinStand);
        std::printf("  [ok] a placement's slack: never past blind_rise_max_cm, never onto a ledge they jumped to\n");
    }
    {
        // The slack still does what it is for: a goblin placed 1 cm over its
        // floor joins the trail of a player walking that floor 5 to 10 m
        // off, and steps up onto it.
        Walker p;
        p.at(500, 0, F);
        p.to(1000, 0, F);
        auto self = creature(0, 0, F - 145);
        self.floor_slack_up_cm = kGoblinStand;
        ChaseCursor cursor;
        const auto target = p.target();
        const auto plan = plan_chase(self, target, cursor, rule, false);
        grounded(plan, self, target);
        assert(plan.reachable() && plan.route.back().z == F + kGoblinStand);
        // Not onto a floor they jumped up to, though: a goblin on its
        // placement, the player's walked floor 15 m and more away, and a
        // 140 cm crate they jumped onto 10 m off -- inside 50 cm and its
        // slack, but a step nobody walked up. It stands.
        Walker q;
        q.at(-3000, 0, F);
        q.to(-1600, 0, F);
        q.jump_to(-1540, 0, F + 140);
        q.to(1000, 0, F + 140);
        auto goblin = creature(1000, -1000, F);
        goblin.floor_slack_up_cm = kGoblinStand;
        ChaseCursor other;
        const auto crate = plan_chase(goblin, q.target(), other, rule, false);
        assert(crate.way == ChaseWay::Stand && !crate.reachable());
        std::printf("  [ok] a placement's slack joins a trail on its own floor, never a segment jumped up to\n");
    }
    {
        // Whose slack it is (`placement_floor_slack_cm`): a creature on its
        // placement, x, y and z; not one that walked off it holding its
        // height (an Approach, a Ride), nor one whose z moved; and not where
        // the landscape's heights stand the placement at its ground plus its
        // standing height.
        const double hx = 1000, hy = 2000, hz = F + 1;
        assert(placement_floor_slack_cm(hx, hy, hz, hx, hy, hz, kGoblinStand, std::nullopt) == kGoblinStand);
        assert(placement_floor_slack_cm(hx, hy, hz, hx + 60, hy - 60, hz, kGoblinStand, std::nullopt) == kGoblinStand);
        assert(placement_floor_slack_cm(hx, hy, hz, hx + 300, hy, hz, kGoblinStand, std::nullopt) == 0);
        assert(placement_floor_slack_cm(hx, hy, hz, hx, hy, hz + 5, kGoblinStand, std::nullopt) == 0);
        assert(placement_floor_slack_cm(hx, hy, F + kGoblinStand, hx, hy, F + kGoblinStand, kGoblinStand, F) == 0);
        assert(placement_floor_slack_cm(hx, hy, hz, hx, hy, hz, kGoblinStand, F - 2000) == kGoblinStand);
        std::printf("  [ok] the slack is a placement's own: on it in x, y and z, and its floor not known\n");
    }
    {
        // Hotfix 2's arrival model (`chase.tree_arrival`): the tree's own
        // ArrivalDistance edge to edge, so a goblin (radius 33) chasing a
        // player (22) with ST_Goblin's 160 stops 215 cm from their centre on
        // one floor, 179.9 cm across 100 cm of height, and -- 170 cm of
        // height, more than the arrival itself -- with the capsules touching
        // on the flat, never within arrival.
        const auto level = arrival_stop(160, 33 + 22, 0);
        assert(level.within && std::abs(level.stop_cm - 215) < 1e-9);
        const auto above = arrival_stop(160, 55, 100);
        assert(above.within && std::abs(above.stop_cm - (55 + std::sqrt(160.0 * 160 - 100 * 100))) < 1e-9);
        assert(std::abs(above.stop_cm - 179.9) < 0.05);
        const auto over = arrival_stop(160, 55, 170);
        assert(!over.within && over.stop_cm == 55);
        assert(!arrival_stop(160, 55, -170).within);
        // The planner stops where it says: straight at a player on its own
        // floor with no trail, 215 cm short of them.
        auto goblin = creature(0, 0, F);
        goblin.arrival_edge_cm = 160;
        goblin.radii_cm = 55;
        ChaseTarget alone;
        alone.key = "p";
        alone.x = 1000;
        alone.z = F + kStand;
        alone.floor_cm = F;
        ChaseCursor cursor;
        const auto straight = plan_chase(goblin, alone, cursor, rule, false);
        assert(straight.way == ChaseWay::Straight && std::abs(straight.stop_short_cm - 215) < 1e-9);
        // Up to a floor it cannot climb, height held: 150 cm up stops at
        // 55 + sqrt(160^2 - 150^2); 170 cm up, with the capsules touching.
        alone.x = 200;
        alone.floor_cm = F + 150;
        alone.z = F + 150 + kStand;
        ChaseCursor up;
        const auto approach = plan_chase(goblin, alone, up, rule, false);
        assert(approach.way == ChaseWay::Approach);
        assert(std::abs(approach.stop_short_cm - (55 + std::sqrt(160.0 * 160 - 150 * 150))) < 1e-9);
        alone.floor_cm = F + 170;
        alone.z = F + 170 + kStand;
        ChaseCursor higher;
        const auto touching = plan_chase(goblin, alone, higher, rule, false);
        assert(touching.way == ChaseWay::Approach && touching.stop_short_cm == 55);
        // Unset, the old stop: 0.8 of its reach (250) from the centre.
        auto legacy = creature(0, 0, F);
        alone.x = 1000;
        alone.floor_cm = F;
        alone.z = F + kStand;
        ChaseCursor old;
        const auto before = plan_chase(legacy, alone, old, rule, false);
        assert(before.way == ChaseWay::Straight && std::abs(before.stop_short_cm - 200) < 1e-9);
        std::printf("  [ok] the tree's arrival, edge to edge: 215 cm level, 179.9 at 100 cm up, touching past it\n");
    }
    {
        // `trail_chase.straight_without_walked_way` (hotfix 2, pulled forward
        // from stage 3): a player 25 m off on its own floor whom no walked
        // ground of theirs joins -- no trail at all, or one nowhere near -- is
        // gone at straight, which the unreachable clock does not count; the
        // old rule stood there, unreachable, past the 15 m blind hop.
        GroundChaseRule strict;
        GroundChaseRule straight_rule;
        straight_rule.straight_without_walked_way = true;
        auto goblin = creature(0, 0, F);
        ChaseTarget far;
        far.key = "p";
        far.x = 2500;
        far.z = F + kStand;
        far.floor_cm = F;
        ChaseCursor a, b;
        const auto stood = plan_chase(goblin, far, a, strict, false);
        assert(stood.way == ChaseWay::Stand && !stood.reachable() && stood.block == ChaseBlock::NoWalkedWay);
        const auto went = plan_chase(goblin, far, b, straight_rule, false);
        assert(went.way == ChaseWay::Straight && went.reachable() && went.ends_at_target);
        // A trail far from it that it cannot join: the same.
        Walker away;
        away.at(5000, 5000, F);
        away.to(2500, 0, F);
        ChaseCursor c, d;
        assert(plan_chase(goblin, away.target(), c, strict, false).way == ChaseWay::Stand);
        assert(plan_chase(goblin, away.target(), d, straight_rule, false).way == ChaseWay::Straight);
        // Never onto a floor a blind hop could not step to: 400 cm up, it
        // still stands.
        far.floor_cm = F + 400;
        far.z = F + 400 + kStand;
        ChaseCursor e;
        assert(plan_chase(goblin, far, e, straight_rule, false).way == ChaseWay::Stand);
        std::printf("  [ok] no walked way joins: straight on a floor it can step to, standing on one it cannot\n");
    }
    {
        // A trail it cannot join, 2.5 m off: the player walked a floor 80 cm
        // over its own, which a blind hop of that length could step to
        // (50 + 0.25 x 250 = 112.5) but a hop onto a trail, a step at most,
        // cannot. With the switch on it goes straight, reachable -- no false
        // unreachable clock; off, up to them with its height held
        // (`Approach`), and -- past `direct_cm` -- it stands.
        GroundChaseRule strict;
        GroundChaseRule straight_rule;
        straight_rule.straight_without_walked_way = true;
        Walker raised;
        raised.at(250, 600, F + 80);
        raised.to(250, 0, F + 80);
        auto goblin = creature(0, 0, F);
        ChaseCursor a, b;
        const auto went = plan_chase(goblin, raised.target(), a, straight_rule, false);
        assert(went.way == ChaseWay::Straight && went.reachable() && went.block == ChaseBlock::None);
        const auto held = plan_chase(goblin, raised.target(), b, strict, false);
        assert(held.way == ChaseWay::Approach && !held.reachable() && held.block == ChaseBlock::Above);
        Walker farther;
        farther.at(450, 600, F + 80);
        farther.to(450, 0, F + 80);
        ChaseCursor c;
        const auto stood = plan_chase(goblin, farther.target(), c, strict, false);
        assert(stood.way == ChaseWay::Stand && stood.block == ChaseBlock::NoWalkedWay && !stood.reachable());
        // A vertical block is still not reachable with the switch on: 300 cm
        // up or down, 10 m off, past both a step and the blind grade's cap.
        for (const double dz : {300.0, -300.0}) {
            Walker cliff;
            cliff.at(1000, 600, F + dz);
            cliff.to(1000, 0, F + dz);
            ChaseCursor d;
            const auto blocked = plan_chase(goblin, cliff.target(), d, straight_rule, false);
            assert(blocked.way == ChaseWay::Stand && !blocked.reachable());
            assert(blocked.block == (dz > 0 ? ChaseBlock::Above : ChaseBlock::Below));
        }
        std::printf("  [ok] a trail it cannot join: straight when the floor fits, never across a cliff\n");
    }
    {
        // `trail_chase.max_detour_ratio` (hotfix 2 stage 3 M4, SERVER): the
        // live log of 2026-10-03 22:51:42 had goblin 95 follow a player's
        // trail 375 points -- about 187 m -- to them 19.9 m away. A player
        // who walked a long loop and came back: the creature joins where the
        // loop began, 1 m off, and its trail ahead is some 189 m.
        Walker loop;
        loop.at(100, 0, F);
        loop.to(100, 8500, F);
        loop.to(1990, 8500, F);
        loop.to(1990, 0, F);
        assert(loop.trail.points().size() > 370);
        auto goblin = creature(0, 0, F);
        const auto target = loop.target();
        // Off (0, the planner's own rule): it follows the whole loop.
        ChaseCursor a;
        const auto round = plan_chase(goblin, target, a, rule, false);
        assert((round.way == ChaseWay::Trail || round.way == ChaseWay::JoinTrail) && round.trail_points_ahead > 370);
        // At 2.0, 189 m of trail against 19.9 m of straight: straight at them.
        GroundChaseRule detour = rule;
        detour.max_detour_ratio = 2.0;
        ChaseCursor b;
        const auto cut = plan_chase(goblin, target, b, detour, false);
        assert(cut.way == ChaseWay::Straight && cut.reachable() && cut.ends_at_target);
        assert(cut.route.size() == 1 && cut.route[0].x == 1990 && cut.route[0].y == 0);
        assert(std::abs(cut.route[0].z - (F + kGoblinStand)) < 1e-9);
        // Never onto a floor a blind hop could not step to: the same loop
        // ending on a floor 300 cm up keeps to the trail.
        Walker up;
        up.at(100, 0, F);
        up.to(100, 8500, F);
        up.to(1990, 8500, F);
        up.to(1990, 2000, F);
        up.to(1990, 0, F + 300);
        ChaseCursor c;
        const auto kept = plan_chase(goblin, up.target(), c, detour, false);
        assert(kept.way == ChaseWay::Trail || kept.way == ChaseWay::JoinTrail);
        // A wall they walked round (the building above) is still gone round
        // at 2.0: its trail ahead is a few times the 2-3 m through the wall,
        // but not `blind_hop_cm` longer than it.
        Walker wall;
        wall.at(0, 0, F);
        wall.to(1100, 0, F);
        wall.to(1100, 200, F);
        wall.to(700, 200, F);
        for (const double x : {200.0, 500.0, 700.0}) {
            auto self = creature(x, 0, F, 150);
            ChaseCursor d;
            const auto plan = plan_chase(self, wall.target(), d, detour, false);
            assert(plan.way != ChaseWay::Straight && plan.reachable() && !plan.route.empty());
            const auto& first = plan.route.front();
            assert((first.y <= rule.corridor_cm || first.x >= 1100 - rule.corridor_cm) && "round, not through");
        }
        std::printf("  [ok] a trail more than twice the straight line and 15 m longer: straight, if the floor fits\n");
    }
    std::printf("test_npc_ground_chase: ok\n");
    return 0;
}
